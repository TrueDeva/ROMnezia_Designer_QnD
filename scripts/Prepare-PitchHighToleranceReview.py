"""Verify retained evidence, freeze sources and prepare matched high-Tolerance excerpts."""
import argparse,csv,hashlib,json,shutil,subprocess,time
from pathlib import Path
import numpy as np
from scipy.io import wavfile

FS=48000
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--root',type=Path,required=True);p.add_argument('--captures',type=Path,required=True)
    args=p.parse_args();start=time.monotonic();root=args.root;out=root/'final-review';repo=Path(__file__).resolve().parent.parent
    if out.exists():raise RuntimeError('Existing frozen review')
    if shutil.disk_usage(root).free<600_000_000_000+30_000_000:raise RuntimeError('Free floor')
    out.mkdir();comparison=root/'comparison-v1';r=json.loads((comparison/'comparison.json').read_text())
    for name,e in r['files'].items():
        if sha(comparison/name)!=e['sha256']:raise RuntimeError('Comparison file changed: '+name)
    native=list(csv.DictReader((root/'additional-native/tracking-new.csv').open()));got=list(csv.DictReader((root/'additional-revised.csv').open()))
    if len(native)!=len(got):raise RuntimeError('Additional native count')
    for a,b in zip(native,got):
        for field in ['stage1_cents','stage2_cents','target_cents']:
            if float(a[field])!=float(b[field]):raise RuntimeError('Additional native mismatch')
    old=root.parent/'pitchfix-flute-revision-20261031/final-review/source/dsp/src/PitchWarble.cpp'
    before=old.read_text(encoding='utf-8');after=(repo/'dsp/src/PitchWarble.cpp').read_text(encoding='utf-8')
    sections={}
    for begin,end in [('void PitchWarble::analyze()','double PitchWarble::read('),('double PitchWarble::read(','void PitchWarble::process(')]:
        a=before[before.index(begin):before.index(end)];b=after[after.index(begin):after.index(end)]
        if a!=b:raise RuntimeError('Detector/shifter changed')
        sections[begin]=hashlib.sha256(b.encode()).hexdigest()
    exe=root/'revised-build/Release/QndMitPitchFile.exe'
    flute=root.parent/'pitchfix-music-20261031/mit-input.f32';saved=root.parent/'pitchfix-flute-revision-20261031/history-shifter-v2/output.f32'
    result=subprocess.run([str(exe),str(flute),str(saved),'100','50','100','--verify'],capture_output=True,text=True,check=True,timeout=20)
    (out/'default-flute-verify.log').write_text(result.stdout)
    clips=[]
    for name,base in [('s100-t90-m126',220),('s100-t99-m126',220),('s100-t100-m126',110)]:
        path=args.captures/name/'capture.wav';cr=json.loads((args.captures/name/'receipt.json').read_text())
        if sha(path)!=cr['files']['capture.wav']['sha256']:raise RuntimeError('Capture changed')
        fs,raw=wavfile.read(path);assert fs==FS
        lag=r['alignment']['hardware_frames'];hardware=np.pad(raw[lag:,0].astype(float)/2**31,(0,lag))
        j=[110,220,440].index(base);a=int((.5+5*j+1.85)*FS);b=a+3*FS
        sequence=[];items=[]
        for variant in ['hardware','baseline','revised']:
            if variant=='hardware':audio=hardware
            else:
                raw=np.fromfile(comparison/f'{name}-{variant}.f32',dtype='<f4').reshape(-1,2)[:,0].astype(float)
                lag=r['alignment']['prototype_frames'];audio=np.pad(raw[lag:],(0,lag))
            clip=audio[a:b].copy();gain=10**(-18/20)/np.sqrt(np.mean(clip*clip));clip*=gain
            fade=np.linspace(0,1,480);clip[:480]*=fade;clip[-480:]*=fade[::-1]
            if not np.isfinite(clip).all() or np.max(np.abs(clip))>.99:raise RuntimeError('Audio headroom')
            sequence.extend([np.repeat(clip[:,None],2,axis=1).astype(np.float32),np.zeros((19200,2),dtype=np.float32)])
            items.append(dict(version=variant,gain_db=float(20*np.log10(gain))))
        file=out/f'{name}-{base}hz-reference-previous-revised.wav';wavfile.write(file,FS,np.concatenate(sequence[:-1]))
        clips.append(dict(file=file.name,sha256=sha(file),base_hz=base,case=name,phrase_start_seconds=a/FS,clip_seconds=3,gap_seconds=.4,edge_fade_ms=10,versions=items))
    sources=['dsp/src/PitchWarble.cpp','dsp/include/qnd/PitchWarble.h','dsp/tests/PitchWarbleTests.cpp',
        'dsp/tests/PitchWarbleControl.cpp','dsp/tests/PitchWarbleTrace.cpp','dsp/tests/PitchWarbleFile.cpp','dsp/CMakeLists.txt',
        'scripts/Compare-PitchHighTolerance.py','scripts/Verify-PitchHighToleranceNative.py',str(Path(__file__).relative_to(repo)),
        'docs/pitchfix-high-tolerance-revision-20261031.md']
    source_hashes={}
    for name in sources:
        target=out/'source'/name;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(repo/name,target);source_hashes[name]=sha(target)
    evidence=['comparison-v1/comparison.json','additional-native/receipt.json','additional-native/tracking-new.csv',
        'baseline-control.csv','revised-control.csv','additional-revised.csv','additional-baseline.csv','additional-comparison.json','final-tests.log','old-tracker-regression.log']
    report=dict(schema=1,date='2026-10-31',status='adaptive-tracker-qualified-at-candidate-boundary-audio-parity-open',
        sources=source_hashes,evidence={name:dict(bytes=(root/name).stat().st_size,sha256=sha(root/name)) for name in evidence},
        unchanged_function_sections_sha256=sections,default_flute_pcm_exact=True,review_audio=clips,
        native_saved_high_tolerance_rows=23400,additional_native_rows=len(native),
        binaries={name:sha(root/'revised-build/Release'/name) for name in ['QndMitPitchFile.exe','QndMitPitchTests.exe','QndMitPitchTrace.exe','QndMitPitchControl.exe']},
        ranges=dict(speed=[50,100,100],tolerance=[50,100,50],mix=[1,100,100],order='min,max,default'),
        budget=dict(seconds=60,bytes=30_000_000),elapsed_seconds=time.monotonic()-start,
        qualification='Native candidate traces match. Physical comparisons improve 9/12 full-section cases; low-frequency exceptions and some step/midpoint timing worsen. No broad hardware audio-parity claim.',
        owner='QnD high-Tolerance tracking',review_after='2026-11-03')
    (out/'receipt.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    total=sum(f.stat().st_size for f in out.rglob('*') if f.is_file())
    if total>30_000_000 or report['elapsed_seconds']>60:raise RuntimeError('Budget')
    print(json.dumps(dict(status=report['status'],bytes=total,review_audio=[x['file'] for x in clips]),indent=2))
if __name__=='__main__':main()
