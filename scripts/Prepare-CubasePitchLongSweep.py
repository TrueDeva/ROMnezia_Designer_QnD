"""Same-size, paired-point long-sweep edits to the owner's exact RIF2 project.

No Cubase/UI execution and no audio generation. All clip records, serializer
references and event counts remain intact. Unknown revisions fail closed.
"""
import argparse
import bisect
import csv
import hashlib
import itertools
import json
from pathlib import Path
import re
import shutil
import struct

PIN='343e276d02e0a8981971fd01462b1483e5398bcaf4a58457b3318db5240c0683'
STEP=13440
SPQ=60/81


def sha(b):return hashlib.sha256(b).hexdigest()


def decode(b):
    assert b[:4]==b'RIF2' and struct.unpack_from('>Q',b,4)[0]==len(b)-16
    assert b.count(b'Pitch Correct\0')==1
    controls={}
    for name,expected_id in [('pitchcorrect',4),('pitchdetect',3),('detune',0),('keepformants',1),('formantshift',2)]:
        token=name.encode()+b'\0';assert b.count(token)==1
        offset=b.index(token);assert struct.unpack_from('<I',b,offset+128)[0]==expected_id
        controls[name]=dict(offset=offset+132,value=struct.unpack_from('<d',b,offset+132)[0])
    start=b.index(b'MAutomationTrackEvent\0');groups=[]
    for m in re.finditer(b'\0'*7+b'\x12',b[start:]):
        offset=start+m.end();tick,value=struct.unpack_from('>df',b,offset)
        if 0<=tick<=1e8 and 0<=value<=1 and b[offset+12:offset+18]==b'\0'*6:
            if not groups or offset-groups[-1][-1]['offset']!=34:groups.append([])
            groups[-1].append(dict(offset=offset,tick=tick,value=value))
    assert [len(g) for g in groups]==[686,520,3]
    lanes={}
    for name,g,tag in zip(['tolerance','speed','bypass'],groups,[0x106c,0x106d,0x1075]):
        tail=b[g[-1]['offset']+18:g[-1]['offset']+148]
        assert tail.count(struct.pack('>I',tag))==1
        assert all(a['tick']<=z['tick'] for a,z in zip(g,g[1:]))
        lanes[name]=g
    first=b.index(b'MAudioEvent\0')+len(b'MAudioEvent\0')+12
    tick,frames=struct.unpack_from('>dd',b,first)
    assert tick==0 and abs(frames-988800)<1e-5
    clips=[dict(offset=first,tick=tick,frames=frames)]
    for m in re.finditer(b'\0'*7+b'\x92\0\0',b[:start]):
        offset=m.end();tick,frames=struct.unpack_from('>dd',b,offset)
        if 0<tick<1e8 and abs(frames-988800)<1:
            clips.append(dict(offset=offset,tick=tick,frames=frames))
    assert len(clips)==360 and [c['tick'] for c in clips]==[i*STEP for i in range(360)]
    tempo=b.index(b'MTempoTrackEvent\0')+len(b'MTempoTrackEvent\0')+10
    assert struct.unpack_from('>I',b,tempo)[0]==1
    assert abs(struct.unpack_from('>f',b,tempo+4)[0]-SPQ)<1e-6
    return dict(controls=controls,lanes=lanes,clips=clips)


def holds(values,count,end):
    """Compress identical adjacent values; use remaining slots on flat plateaus."""
    points=[(0.,values[0]/100)]
    for i in range(1,len(values)):
        if values[i]!=values[i-1]:points.extend(((i*STEP-.01,values[i-1]/100),(i*STEP,values[i]/100)))
    points.append((end-.01,values[-1]/100))
    minimum=len(points);assert minimum<=count
    # Redundant midpoint nodes on the longest flat span cannot introduce a ramp.
    while len(points)<count:
        choices=[(z[0]-a[0],i) for i,(a,z) in enumerate(zip(points,points[1:])) if a[1]==z[1]]
        width,i=max(choices);assert width>1
        a,z=points[i:i+2];points.insert(i+1,((a[0]+z[0])/2,a[1]))
    return points,minimum


def evaluate(points,tick):
    index=bisect.bisect_right([p[0] for p in points],tick)-1
    if index<0:return points[0][1]
    if index>=len(points)-1:return points[-1][1]
    a,z=points[index:index+2];return a[1]+(z[1]-a[1])*(tick-a[0])/(z[0]-a[0])


def main():
    ap=argparse.ArgumentParser();ap.add_argument('--root',type=Path,required=True);args=ap.parse_args()
    root=args.root;source=root/'PitchTest-Stepped-LongProject.cpr';original=source.read_bytes()
    assert sha(original)==PIN,'Owner project changed; re-qualify before patching'
    layout=decode(original)
    assert shutil.disk_usage(root).free>600_010_000_000
    destination=root/'PitchTest-Stepped-LongSweep.cpr';report=root/'cubase-long-sweep.json';csv_path=root/'cubase-long-sweep-schedule.csv'
    assert not any(p.exists() for p in [destination,report,csv_path]),'Refusing overwrite'
    levels=list(range(50,101,5))
    grid=list(itertools.product(levels,repeat=2))
    reversed_order=[(s,t) for t in reversed(levels) for s in reversed(levels)]
    focus=list(itertools.product([80,85,88,89,90,91,92,95,100],[50,60,70,75,80,85,90,95,100]))
    schedule=[dict(clip=0,phase='dry',speed=90,tolerance=90,bypass=1)]
    for phase,cases in [('grid_speed_major',grid),('grid_tolerance_major_reverse',reversed_order),('speed90_focus',focus),('anchors',[(s,s) for _ in range(12) for s in (75,90,100)])]:
        for s,t in cases:schedule.append(dict(clip=len(schedule),phase=phase,speed=s,tolerance=t,bypass=0))
    assert len(schedule)==360
    end=len(schedule)*STEP;points={};minimum={}
    for name in ['speed','tolerance']:
        points[name],minimum[name]=holds([c[name] for c in schedule],len(layout['lanes'][name]),end)
    points['bypass']=[(0.,1.),(STEP-.01,1.),(float(STEP),0.)]
    b=bytearray(original);allowed=set()
    for name,events in layout['lanes'].items():
        assert len(events)==len(points[name])
        for event,(tick,value) in zip(events,points[name]):
            offset=event['offset'];struct.pack_into('>df',b,offset,tick,value);allowed.update(range(offset,offset+12))
    for key in ['pitchcorrect','pitchdetect']:
        offset=layout['controls'][key]['offset'];struct.pack_into('<d',b,offset,90.);allowed.update(range(offset,offset+8))
    # Existing seconds-domain export locators. End includes the final silent gap.
    for locator,value in [(b'Cycle Left\0',0.),(b'Cycle Right\0',end/480*SPQ)]:
        assert b.count(locator)==1
        start=b.index(locator)+len(locator);pattern=b'\0\0\0\x05Time\0\0\x04'
        offset=b.index(pattern,start,start+30)+len(pattern)
        assert bytes(b[offset+8:offset+13])==b'\0\0\0\x07D'
        struct.pack_into('>d',b,offset,value);allowed.update(range(offset,offset+8))
    after=decode(b);changed=[i for i,(a,z) in enumerate(zip(original,b)) if a!=z]
    assert len(b)==len(original) and set(changed)<=allowed
    assert layout['clips']==after['clips']
    proofs=[]
    for name in ['speed','tolerance','bypass']:
        parsed=[(e['tick'],e['value']) for e in after['lanes'][name]]
        assert all(a[0]<z[0] for a,z in zip(parsed,parsed[1:]))
        for case,clip in zip(schedule,after['clips']):
            begin=clip['tick'];finish=begin+clip['frames']/48000*480/SPQ
            probes=[begin,finish]+[t for t,v in parsed if begin<=t<=finish]
            expected=case[name] if name=='bypass' else case[name]/100
            assert all(abs(evaluate(parsed,t)-expected)<1e-6 for t in probes),(name,case)
        for a,z in zip(parsed,parsed[1:]):
            if a[1]!=z[1]:
                assert abs(z[0]-a[0]-.01)<1e-6
                assert any(clip['tick']+clip['frames']/48000*480/SPQ<a[0] and z[0]<=clip['tick']+STEP for clip in after['clips'])
        proofs.append(dict(lane=name,points=len(parsed),complete_clip_plateaus_verified=360,strict_time_order=True,transitions_in_silence=True))
    for case in schedule:
        case['start_tick']=case['clip']*STEP;case['start_seconds']=case['start_tick']/480*SPQ
        case['bass_seconds']=case['start_seconds'];case['lead_seconds']=case['start_seconds']+10.6
        case['duration_seconds']=20.6
    fields=list(schedule[0])
    with csv_path.open('w',encoding='utf-8',newline='') as f:
        w=csv.DictWriter(f,fieldnames=fields);w.writeheader();w.writerows(schedule)
    destination.write_bytes(b)
    receipt=dict(status='gated_copy_prepared_for_owner_Cubase_export',owner='QnD Tape Warble 2',review_after='2026-11-04',
        source=dict(path=str(source),sha256=sha(original)),output=dict(path=str(destination),sha256=sha(b)),script_sha256=sha(Path(__file__).read_bytes()),
        source_bytes=len(original),output_bytes=len(b),changed_byte_count=len(changed),changed_byte_offsets=changed,
        proof=proofs,minimum_points=minimum,schedule=schedule,
        export=dict(start_seconds=0,end_seconds=end/480*SPQ,sample_rate=48000,channels=2,pcm24_expected_audio_bytes=round(end/480*SPQ*48000*6),float32_expected_audio_bytes=round(end/480*SPQ*48000*8)),
        stats=dict(total_clips=360,processed_clips=359,unique_parameter_pairs=len({(c['speed'],c['tolerance']) for c in schedule[1:]}),broad_grid_passes=2,focus_cases=81,anchor_cases=36),
        controls_before=layout['controls'],controls_after=after['controls'],
        qualification=['All source clip records, audio and serializer references are unchanged.',
            'Every audio interval is proven flat by checking its endpoints and every contained linear-automation knot.',
            'All changed-value segments are 0.01 tick and wholly within inter-clip silence.',
            'Initial 81 BPM timing follows saved single-tempo payload and prior owner native export; approximate seconds use exact rational BPM.',
            'Only this exact owner source hash is admitted; same-size scalar edits only.',
            'The same two musical phrases repeat. This extends control/history/repeatability coverage, not patch diversity.',
            'Native loading/export and listening remain owner steps; no new native audio generated.'],
        budgets=dict(preparation_bytes=2000000,preparation_files=5,expected_max_float_export_bytes=2900000000,min_free_bytes=600000000000))
    report.write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    assert source.read_bytes()==original
    print(json.dumps(dict(project=str(destination),schedule=str(csv_path),report=str(report),proof=proofs,stats=receipt['stats'],export=receipt['export']),indent=2))


if __name__=='__main__':main()
