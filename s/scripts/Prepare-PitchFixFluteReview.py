"""Freeze revised sources and join verified, level-matched reference/revision audio."""
import argparse,hashlib,json,shutil,sys,time
from pathlib import Path
import numpy as np
from scipy.io import wavfile

def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--root',type=Path,required=True);args=p.parse_args()
    started=time.monotonic();root=args.root;out=root/'final-review';repo=Path(__file__).resolve().parent.parent
    if out.exists() and any(out.iterdir()):raise RuntimeError('Existing frozen review')
    if shutil.disk_usage(root).free<600_000_000_000+50_000_000:raise RuntimeError('Free floor')
    out.mkdir(exist_ok=True);analysis=root/'history-shifter-v2';report=json.loads((analysis/'analysis.json').read_text())
    clips=[];inputs={}
    for name in ['hardware','candidate']:
        path=analysis/'previews'/(name+'.wav');key='previews/'+name+'.wav'
        entry=report['files'].get(key,report['files'].get(key.replace('/','\\')))
        if entry is None:raise RuntimeError('Missing preview record')
        if sha(path)!=entry['sha256']:raise RuntimeError('Preview identity')
        fs,a=wavfile.read(path)
        if fs!=48000 or a.dtype!=np.float32 or not np.isfinite(a).all():raise RuntimeError('Audio format')
        inputs[name]=dict(path=str(path),sha256=sha(path),frames=len(a),rms_dbfs=float(10*np.log10(np.mean(a.astype(float)**2))))
        clips.append(a)
    if abs(inputs['hardware']['rms_dbfs']-inputs['candidate']['rms_dbfs'])>.001:raise RuntimeError('Level mismatch')
    sequence=out/'reference-then-revised.wav'
    wavfile.write(sequence,48000,np.concatenate([clips[0],np.zeros((24000,2),dtype=np.float32),clips[1]]))
    sources=['dsp/include/qnd/PitchWarble.h','dsp/src/PitchWarble.cpp','dsp/tests/PitchWarbleTrace.cpp',
             'dsp/tests/PitchWarbleTests.cpp','dsp/tests/PitchWarbleFile.cpp','dsp/CMakeLists.txt',
             'scripts/Diagnose-PitchFixFlute.py','scripts/Compare-PitchFixFluteRevisions.py',str(Path(__file__).relative_to(repo)),
             'docs/pitchfix-detector-shifter-revision-20261031.md']
    identities={}
    for name in sources:
        target=out/'source'/name;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(repo/name,target);identities[name]=sha(target)
    build=root/'revised-build/Release'
    evidence=[root/'final-pcm-verify.log',root/'final-tests.log',root/'rejected-core-regression.log',root/'comparison/comparison.json',root/'comparison/fundamentals.csv',root/'comparison/revision-comparison.png',
              analysis/'analysis.json',analysis/'output.f32',analysis/'trace.csv']
    receipt=dict(schema=1,date='2026-10-31',status='revised-prototype-tested-musical-review-pending',sources=identities,
        executables={name:sha(build/name) for name in ['QndMitPitchFile.exe','QndMitPitchTests.exe','QndMitPitchTrace.exe']},
        evidence={str(f.relative_to(root)):dict(bytes=f.stat().st_size,sha256=sha(f)) for f in evidence},
        review_audio=dict(file=sequence.name,sha256=sha(sequence),order=['retained hardware Pitch Fix','revised independent prototype'],gap_seconds=.5,inputs=inputs),
        controls=dict(speed=[50,100,100],tolerance=[50,100,50],mix=[1,100,100],order='min,max,default'),
        producer_sha256=sha(Path(__file__)),python=sys.version,elapsed_seconds=time.monotonic()-started,
        owner='QnD Pitch Fix revision',review_after='2026-11-03',budgets=dict(bytes=50_000_000,seconds=60),
        limits=['Same previously inspected Flute performance, not independent generalization evidence','Raw detector retained; period history is empirically designed','Native high-Tolerance tracker and shifter parity unqualified','No new hardware capture or application integration'])
    (out/'receipt.json').write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    total=sum(f.stat().st_size for f in out.rglob('*') if f.is_file())
    if total>50_000_000 or receipt['elapsed_seconds']>60:raise RuntimeError('Review budget')
    print(json.dumps(dict(status=receipt['status'],bytes=total,review_audio=str(sequence),inputs=inputs),indent=2))
if __name__=='__main__':main()
