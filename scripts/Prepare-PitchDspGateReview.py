"""Pin the DSP edge/gate investigation without changing the product or captures."""
import argparse,hashlib,json,py_compile,shutil,time
from pathlib import Path

def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--root',type=Path,required=True)
    args=p.parse_args();root=args.root;repo=Path(__file__).resolve().parents[1];start=time.monotonic()
    if (root/'receipt.json').exists() or (root/'source').exists():raise RuntimeError('Existing final evidence')
    if shutil.disk_usage(root).free<600_000_000_000+1_000_000:raise RuntimeError('Free floor')
    previous=root.parent/'pitchfix-residual-attribution-20261031';pr=json.loads((previous/'receipt.json').read_text())
    product={}
    for name,h in pr['preserved_core_sha256'].items():
        if sha(repo/name)!=h:raise RuntimeError('Product changed: '+name)
        product[name]=h
    tests='dsp/tests/PitchWarbleTests.cpp'
    if sha(repo/tests)!=pr['sources'][tests]:raise RuntimeError('Test source changed')
    product[tests]=sha(repo/tests)
    exe=previous/'verification-build/Release/PitchResidualTests.exe'
    if sha(exe)!=pr['executables']['verification-build/Release/PitchResidualTests.exe']:raise RuntimeError('Test executable changed')
    file_exe=root.parent/'pitchfix-high-tolerance-20261031/revised-build/Release/QndMitPitchFile.exe'
    if sha(file_exe)!='c8183324b0ff33857197785627f19091ce35240a77c067863058963be731b24c':raise RuntimeError('File verifier changed')
    if 'checks passed; allocations=0' not in (root/'preservation-tests.log').read_text():raise RuntimeError('Test log')
    if 'frames=768000 nominal_delay_frames=1152' not in (root/'default-flute-verify.log').read_text():raise RuntimeError('Flute log')
    comparison=json.loads((root/'analysis/comparison.json').read_text())
    for path,h in comparison['inputs'].items():
        if sha(Path(path))!=h:raise RuntimeError('Analysis input changed')
    native=json.loads((root/'native-boundary-v1/receipt.json').read_text())
    if len(native['gain_cases'])!=160 or not comparison['native_program_equal']:raise RuntimeError('Native qualification count')
    sources=['scripts/Trace-PitchDspUpload.py','scripts/Verify-PitchDspGateBoundary.py',
        'scripts/Trace-PitchDetectorDiscriminator.py','scripts/Replay-PitchSoftwareEdges.py',
        'scripts/Replay-PitchCandidateEdges.py','scripts/Analyze-PitchDspGate.py',
        'scripts/Prepare-PitchDspGateReview.py','scripts/Trace-PitchCandidateFirmware.py',
        'docs/pitchfix-dsp-edge-gate-20261031.md']
    for name in sources:
        target=root/'source'/name;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(repo/name,target)
        if name.endswith('.py'):
            cache=root/'syntax-check'/(Path(name).stem+'.pyc');cache.parent.mkdir(exist_ok=True)
            py_compile.compile(str(repo/name),cfile=str(cache),doraise=True)
    failures=[dict(stage='first firmware export invocation',error='Output parent did not exist; no export was written; directory created before retry.'),
        dict(stage='pc-discriminator-1',error='OverflowError converting x64 image base to a Java int. Source/project retained; subsequent producer uses address strings.')]
    (root/'first-failures.json').write_text(json.dumps(failures,indent=2)+'\n')
    records={str(p.relative_to(root)).replace('\\','/'):dict(bytes=p.stat().st_size,sha256=sha(p)) for p in root.rglob('*') if p.is_file()}
    size=sum(e['bytes'] for e in records.values())
    if size>100_000_000 or time.monotonic()-start>60:raise RuntimeError('Budget')
    result=dict(schema=1,date='2026-10-31',status='native-upload-gain-and-packet-boundary-qualified-dsp-edge-repair-open',task_id=1334,
        preserved_product=product,default_flute_pcm_exact=True,frames=768000,tests_passed=True,processing_allocations=0,
        sources={name:sha(repo/name) for name in sources},reused_executables={str(exe):sha(exe),str(file_exe):sha(file_exe)},
        native_gain_cases=160,packet_flag_trajectories=2,packet_updates_per_trajectory=40,
        firmware_program_steps=87,firmware_register_writes=4026,hybrid_rows=sum(json.loads(p.read_text()).get('rows',0) for p in root.glob('hybrid-*/receipt.json')),
        qualification='ARM initialization, gain updater and packet consumer executed. SSP3/S7 instructions themselves not executed. Cubase detector is a separate discriminator; optional native-word/threshold/gain/simple-peak substitutions are experiments. Simple-peak variants replace the original software helper despite broader wording in their early receipts. No production repair admitted.',
        evidence=records,total_bytes_before_receipt=size,free_bytes=shutil.disk_usage(root).free,seconds=time.monotonic()-start,
        budget=dict(seconds=60,bytes=100_000_000),owner='QnD DSP edge/gate',review_after='2026-11-03')
    (root/'receipt.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({k:result[k] for k in ['status','native_gain_cases','hybrid_rows','default_flute_pcm_exact','tests_passed','total_bytes_before_receipt','free_bytes']}))
if __name__=='__main__':main()
