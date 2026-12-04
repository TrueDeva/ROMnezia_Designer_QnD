"""Inspect and patch only the owner's qualified PitchTest RIF2 template.

No Cubase execution or audio rendering. Same-size field edits preserve the
serializer's absolute references; an unknown layout fails closed.
"""
import argparse
import hashlib
import itertools
import json
from pathlib import Path
import re
import shutil
import struct

UID = b'10F9FE4142694F1EAC21E294B42577C6'
PIN = '71d61797cedd3808884b94452f2c32864adea04130e5e054de0aaa9556a50938'


def sha(b):
    return hashlib.sha256(b).hexdigest()


def inspect(b):
    assert b[:4] == b'RIF2' and struct.unpack_from('>Q', b, 4)[0] == len(b)-16
    assert b.count(b'Pitch Correct\0') == 1
    controls = {}
    for name in ('detune', 'keepformants', 'formantshift', 'pitchcorrect', 'pitchdetect'):
        raw = name.encode()+b'\0'
        assert b.count(raw) == 1
        offset = b.index(raw)
        controls[name] = dict(id=struct.unpack_from('<I', b, offset+128)[0],
                              offset=offset+132, value=struct.unpack_from('<d', b, offset+132)[0])
    assert controls['pitchcorrect']['id'] == 4 and controls['pitchdetect']['id'] == 3
    start = b.index(b'MAutomationTrackEvent\0')
    stop = b.index(b'CmDrumMap', start) if b'CmDrumMap' in b[start:] else start+3500
    # MParamEvent's 18-byte payload: big-endian time, normalized float, six zeros.
    events = []
    for m in re.finditer(b'\x00'*7+b'\x12', b[start:stop]):
        offset = start+m.end()
        tick, value = struct.unpack_from('>df', b, offset)
        if 0 <= tick <= 300000 and 0 <= value <= 1 and b[offset+12:offset+18] == b'\0'*6:
            events.append(dict(offset=offset, tick=tick, normalized=value))
    groups = []
    for event in events:
        if not groups or event['offset']-groups[-1][-1]['offset'] != 34:
            groups.append([])
        groups[-1].append(event)
    assert [len(x) for x in groups] == [16, 17, 3], [len(x) for x in groups]
    lanes = {}
    for expected, group, tag in zip(('tolerance', 'speed', 'bypass'), groups, (0x106c, 0x106d, 0x1075)):
        end = group[-1]['offset']+18
        window = b[end:end+120]
        assert window.count(struct.pack('>I', tag)) == 1
        assert all(a['tick'] <= z['tick'] for a,z in zip(group,group[1:]))
        lanes[expected] = dict(host_tag=tag, events=group)
    # Twenty existing repeated MAudioEvent records. Their positions are in ticks;
    # duration is in audio frames. This is a template-specific bounded decoder.
    first = b.index(b'MAudioEvent\0')+len(b'MAudioEvent\0')+12
    assert first == 0x70f
    clips = [dict(offset=first, tick=struct.unpack_from('>d',b,first)[0],
                  frames=struct.unpack_from('>d',b,first+8)[0])]
    ref = bytes.fromhex('80000000000005e6')
    for m in re.finditer(re.escape(ref), b[:start]):
        if struct.unpack_from('>Q',b,m.end())[0] != 0x92:
            continue
        pos = m.end()+10
        tick, frames = struct.unpack_from('>dd', b, pos)
        if 0 < tick < 300000 and abs(frames-988800) < 1:
            clips.append(dict(offset=pos,tick=tick,frames=frames))
    assert len(clips) == 20, len(clips)
    assert [x['tick'] for x in clips] == [13440*i for i in range(20)]
    return dict(controls=controls,lanes=lanes,clips=clips)


def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--project',type=Path,required=True)
    ap.add_argument('--root',type=Path,required=True)
    args=ap.parse_args()
    original=args.project.read_bytes()
    assert sha(original)==PIN, 'Saved template changed; inspect and qualify the new revision first.'
    before=inspect(original)
    assert shutil.disk_usage(args.root).free > 600_000_000_000+300_000_000
    args.root.mkdir(parents=True,exist_ok=True)
    output=args.root/'PitchTest-Automated-4x4.cpr'
    report=args.root/'cubase-session-sweep.json'
    snapshot=args.root/'PitchTest-owner-template.cpr'
    assert not any(p.exists() for p in (output,report,snapshot)), 'Refusing overwrite'
    cases=list(itertools.product((50,75,90,100),repeat=2))
    patched=bytearray(original)
    # Unchanged event counts and record sizes: no pointer/length rewriting needed.
    for event,(speed,tolerance),clip in zip(before['lanes']['tolerance']['events'],cases,before['clips'][1:17]):
        struct.pack_into('>df',patched,event['offset'],clip['tick'],tolerance/100)
    speed_points=[(0,90)]+[(before['clips'][i+1]['tick'],s) for i,(s,t) in enumerate(cases)]
    for event,(tick,value) in zip(before['lanes']['speed']['events'],speed_points):
        struct.pack_into('>df',patched,event['offset'],tick,value/100)
    for event,(tick,value) in zip(before['lanes']['bypass']['events'],[(0,1),(13439.99,1),(13440,0)]):
        struct.pack_into('>df',patched,event['offset'],tick,value)
    for key,value in (('pitchcorrect',90),('pitchdetect',90)):
        struct.pack_into('<d',patched,before['controls'][key]['offset'],value)
    after=inspect(patched)
    allowed=set()
    for lane in before['lanes'].values():
        for e in lane['events']: allowed.update(range(e['offset'],e['offset']+12))
    for key in ('pitchcorrect','pitchdetect'):
        o=before['controls'][key]['offset'];allowed.update(range(o,o+8))
    changed=[i for i,(a,z) in enumerate(zip(original,patched)) if a!=z]
    assert set(changed)<=allowed and len(original)==len(patched)
    for name,lane in after['lanes'].items():
        assert [x['tick'] for x in lane['events']] == sorted(x['tick'] for x in lane['events'])
    receipt=dict(status='prepared_project_not_yet_loaded_or_rendered',
        owner='QnD Tape Warble 2',review_after='2026-11-04',
        source=dict(path=str(args.project),sha256=sha(original)),
        script_sha256=sha(Path(__file__).read_bytes()),output=dict(path=str(output),sha256=sha(patched)),
        changed_byte_count=len(changed),changed_byte_offsets=changed,
        original=before,prepared=after,
        sweep=[dict(clip=i+1,speed=s,tolerance=t,tick=13440*(i+1)) for i,(s,t) in enumerate(cases)],
        dry_clip=0,unused_trailing_clips=[17,18,19],
        qualification=['Only this exact saved template is qualified for binary patching.',
            'The first clip is bypassed; next 16 clips form a complete 4x4 coarse grid.',
            'Last three existing clips retain 100/100 and are excluded from the sweep.',
            'Timing remains in original project ticks. Wall-clock placement must be checked in Cubase.',
            'Plugin state stays neutral except candidate Speed/Tolerance 90/90 initialization.',
            'No native audio or round-trip-load qualification yet. Existing media paths stay unchanged.',
            'Automation changes continuously in one instance; per-case plugin reset is not claimed.'],
        budgets=dict(bytes=300_000_000,files=200,render_seconds=720,min_free_bytes=600_000_000_000))
    snapshot.write_bytes(original)
    output.write_bytes(patched)
    report.write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    assert args.project.read_bytes()==original
    print(json.dumps(dict(output=str(output),report=str(report),changed_bytes=len(changed),cases=len(cases))))


if __name__=='__main__': main()
