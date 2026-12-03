"""Prepare one isolated MIT reset/stereo candidate; no product integration."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import time


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def main():
    ap=argparse.ArgumentParser();ap.add_argument('--root',type=Path,required=True)
    ap.add_argument('--protected',action='store_true',help='Retain isolated v8 uncertainty protection')
    a=ap.parse_args();repo=Path(__file__).resolve().parents[1]
    variant=a.root/('native-reset-protected-stereo-v11' if a.protected else 'native-reset-stereo-v10');build=variant/'build'
    assert not variant.exists() and shutil.disk_usage(a.root).free>600_500_000_000
    cpp=(a.root/'transition-repair-v8/TapeWarble2.cpp') if a.protected else repo/'dsp/src/TapeWarble2.cpp'
    header=(a.root/'transition-repair-v8/include/qnd/TapeWarble2.h') if a.protected else repo/'dsp/include/qnd/TapeWarble2.h'
    source=cpp.read_text(encoding='utf-8');h=header.read_text(encoding='utf-8')
    old='if(!valid){lostAge_+=1;if(lostAge_>20)correction_=toward(correction_,0,std::max(.25,std::abs(correction_)/40));if(lostAge_>=60){acquired_=false;adaptive_=false;}return correction_;}'
    assert source.count(old)==1
    new='''if(!valid){
        // Independently authored validity boundary, informed by native traces.
        // Never apply the previous note's correction after a lost-lock gap.
        lostAge_+=1;correction_=0;age_=0;largeAge_=0;
        acquired_=adaptive_=provisional_=false;reseed_=true;
        acquisitionTicks_=acquisitionCount_=0;return 0;
    }'''
    if a.protected:new=new.replace('acquired_=adaptive_=provisional_=false;','acquired_=adaptive_=provisional_=transition_=false;')
    source=source.replace(old,new)
    if '#include <cmath>' not in h:h=h.replace('#include <cstddef>','#include <cstddef>\n#include <cmath>')
    anchor='    double correctionCents() const noexcept {return controller_.correctionCents();}'
    assert h.count(anchor)==1
    if 'diagnosticTrackedCents()' not in h:h=h.replace(anchor,anchor+'''
    double diagnosticTrackedCents() const noexcept {return controller_.trackedCents();}
    bool diagnosticVoiced() const noexcept {return voiced_;}
    double diagnosticRatioCents() const noexcept {return 1200*std::log2(ratio_);}
''')
    (variant/'include/qnd').mkdir(parents=True)
    (variant/'TapeWarble2.cpp').write_text(source,encoding='utf-8')
    (variant/'include/qnd/TapeWarble2.h').write_text(h,encoding='utf-8')
    commands=[['cmake','-S',str(repo/'scripts/native/tape-warble2-sweep'),'-B',str(build),
        '-G','Visual Studio 17 2022','-A','x64',
        '-DQND_TAPE_WARBLE2_SOURCE='+str(variant/'TapeWarble2.cpp'),
        '-DQND_TAPE_WARBLE2_INCLUDE='+str(variant/'include'),
        '-DQND_TAPE_WARBLE2_SPLIT_STEREO=ON','-DQND_TAPE_WARBLE2_RICH_TRACE=ON'],
        ['cmake','--build',str(build),'--config','Release','--target','QndTapeWarble2Sweep',
        'QndTapeWarble2Trace','QndTapeWarble2CoreTests','QndTapeWarble2AcquisitionTests']]
    manifest=dict(owner='QnD Tape Warble 2 / RMNZ-876',review_after='2026-11-04',
        policy='Immediate invalid-pitch correction clear and reseed; two independent mono render cores',
        admission='isolated offline experiment, not integrated or musically accepted',
        base_sources={str(p):sha(p) for p in (cpp,header)},commands=commands,
        producer_sha256=sha(Path(__file__)),
        budgets=dict(bytes=500_000_000,files=500,seconds=1200,min_free_bytes=600_000_000_000),
        unchanged=['Estimator, confidence, trusted tracking, weak-entry policy, shifter and control laws',
            'Product source, VSTi, hardware PitchWarble, state, MIDI and installed binaries'])
    (variant/'variant.json').write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
    shutil.copyfile(__file__,variant/'producer.py')
    start=time.monotonic()
    for i,command in enumerate(commands):
        r=subprocess.run(command,capture_output=True,text=True,timeout=180)
        (variant/f'build-{i}.log').write_text(r.stdout+r.stderr,encoding='utf-8');r.check_returncode()
    for name in ('QndTapeWarble2CoreTests','QndTapeWarble2AcquisitionTests'):
        r=subprocess.run([str(build/'Release'/f'{name}.exe')],capture_output=True,text=True,timeout=120)
        (variant/f'{name}.log').write_text(r.stdout+r.stderr,encoding='utf-8')
        if name=='QndTapeWarble2AcquisitionTests' and a.protected:
            # Retain the known v8 trusted/uncertain-policy conflict, not a pass.
            manifest['legacy_acquisition_test']=dict(returncode=r.returncode,output=r.stdout+r.stderr)
            (variant/'variant.json').write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
        else:assert r.returncode==0, f'{name} failed; preserve first failure'
    assert sha(cpp)==manifest['base_sources'][str(cpp)] and sha(header)==manifest['base_sources'][str(header)]
    print(json.dumps(dict(variant=str(variant),renderer=str(build/'Release/QndTapeWarble2Sweep.exe'),seconds=time.monotonic()-start)))


if __name__=='__main__':main()
