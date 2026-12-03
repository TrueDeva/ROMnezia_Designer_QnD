"""Prepare paired hold/jump points in two bounded Cubase sweep copies.

The qualified template has room for eight pairs per lane. Preserve all record
sizes/references by splitting the 16 cells across two projects.
"""
import argparse
import importlib.util
import itertools
import json
from pathlib import Path
import shutil
import struct


def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--root',type=Path,required=True)
    args=ap.parse_args()
    module_path=Path(__file__).with_name('Prepare-CubasePitchSweep.py')
    spec=importlib.util.spec_from_file_location('session_inspector',module_path)
    module=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    root=args.root
    source=root/'PitchTest-owner-template.cpr'
    original=source.read_bytes()
    assert module.sha(original)==module.PIN
    layout=module.inspect(original)
    assert shutil.disk_usage(root).free>=600_010_000_000
    outputs=[root/f'PitchTest-Stepped-{part}.cpr' for part in ('A','B')]
    report=root/'cubase-stepped-sweep.json'
    assert not any(p.exists() for p in outputs+[report]), 'Refusing overwrite'
    grid=list(itertools.product((50,75,90,100),repeat=2))
    receipt=dict(status='prepared_for_owner_export_not_yet_rendered',
        owner='QnD Tape Warble 2',review_after='2026-11-04',
        source_sha256=module.sha(original),script_sha256=module.sha(Path(__file__).read_bytes()),
        inspector_sha256=module.sha(module_path.read_bytes()),parts=[],
        qualification=['Paired points hold each setting over the complete 20.6-second musical clip.',
            'Transitions occur in the following silent gap, in 0.01 project tick.',
            'A and B each use the first nine clips only: dry plus eight matrix cells.',
            'Eleven trailing template clips remain, excluded by the prepared export locators.',
            'Export timing uses the 81 BPM observed in the owner native render.',
            'No VSTi integration, vendor DSP import, project loading or new native render claimed.'])
    for part,path,cases in zip(('A','B'),outputs,(grid[:8],grid[8:])):
        b=bytearray(original)
        allowed=set()
        for name,param_index in (('tolerance',1),('speed',0)):
            points=[]
            if name=='speed': points.append((0,cases[0][0]/100))
            for i,pair in enumerate(cases):
                # Jump is immediately before the next clip starts, after the
                # prior clip has finished. Linear interpolation elsewhere is flat.
                begin=13440*(i+1)
                end=13440*(i+2)-0.01
                points.extend(((begin,pair[param_index]/100),(end,pair[param_index]/100)))
            events=layout['lanes'][name]['events']
            assert len(events)==len(points)
            for event,(tick,value) in zip(events,points):
                offset=event['offset']
                struct.pack_into('>df',b,offset,tick,value)
                allowed.update(range(offset,offset+12))
        for event,(tick,value) in zip(layout['lanes']['bypass']['events'],((0,1),(13439.99,1),(13440,0))):
            offset=event['offset'];struct.pack_into('>df',b,offset,tick,value)
            allowed.update(range(offset,offset+12))
        for key,value in (('pitchcorrect',cases[0][0]),('pitchdetect',cases[0][1])):
            offset=layout['controls'][key]['offset']
            struct.pack_into('<d',b,offset,value);allowed.update(range(offset,offset+8))
        # Existing transport locator FAttributes: Time double in seconds, Domain=1.
        for locator,value in ((b'Cycle Left\0',0.0),(b'Cycle Right\0',9*28*60/81)):
            assert b.count(locator)==1
            start=b.index(locator)+len(locator)
            pattern=b'\x00\x00\x00\x05Time\x00\x00\x04'
            offset=b.index(pattern,start,start+30)+len(pattern)
            assert bytes(b[offset+8:offset+13])==b'\x00\x00\x00\x07D'
            struct.pack_into('>d',b,offset,value);allowed.update(range(offset,offset+8))
        parsed=module.inspect(b)
        for name,which in (('tolerance',1),('speed',0)):
            es=parsed['lanes'][name]['events']
            for i,pair in enumerate(cases):
                first=2*i+(name=='speed')
                a,z=es[first:first+2]
                assert a['tick']==13440*(i+1) and z['tick']==13440*(i+2)-.01
                assert abs(a['normalized']-pair[which]/100)<1e-6 and a['normalized']==z['normalized']
                assert (z['tick']-a['tick'])*60/81/480 > 20.6
        changed=[i for i,(a,z) in enumerate(zip(original,b)) if a!=z]
        assert len(b)==len(original) and set(changed)<=allowed
        path.write_bytes(b)
        receipt['parts'].append(dict(part=part,path=str(path),sha256=module.sha(b),
            changed_byte_count=len(changed),export_start_seconds=0,export_end_seconds=9*28*60/81,
            cases=[dict(clip=i+1,speed=s,tolerance=t,start_seconds=(i+1)*28*60/81,
                        bass_seconds=(i+1)*28*60/81,lead_seconds=(i+1)*28*60/81+10.6)
                   for i,(s,t) in enumerate(cases)]))
    report.write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    assert source.read_bytes()==original
    print(json.dumps(dict(projects=[str(p) for p in outputs],report=str(report),
                         export_seconds_per_project=9*28*60/81)))


if __name__=='__main__':main()
