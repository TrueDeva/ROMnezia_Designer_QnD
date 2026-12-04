"""Pin the bounded candidate/clock study and verify unchanged product identities."""
import argparse,hashlib,json,shutil,time
from pathlib import Path

def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--root',type=Path,required=True)
    args=p.parse_args();root=args.root;repo=Path(__file__).resolve().parents[1];start=time.monotonic()
    if (root/'receipt.json').exists() or (root/'source').exists():raise RuntimeError('Existing final evidence')
    if shutil.disk_usage(root).free<600_000_000_000+1_000_000:raise RuntimeError('Free floor')
    previous=root.parent/'pitchfix-residual-attribution-20261031'
    pr=json.loads((previous/'receipt.json').read_text());preserved={}
    for name,want in pr['preserved_core_sha256'].items():
        actual=sha(repo/name)
        if actual!=want:raise RuntimeError('Product changed: '+name)
        preserved[name]=actual
    tests='dsp/tests/PitchWarbleTests.cpp'
    if sha(repo/tests)!=pr['sources'][tests]:raise RuntimeError('Test source changed')
    preserved[tests]=sha(repo/tests)
    exe=previous/'verification-build/Release/PitchResidualTests.exe'
    if sha(exe)!=pr['executables']['verification-build/Release/PitchResidualTests.exe']:raise RuntimeError('Test executable identity')
    if 'checks passed; allocations=0' not in (root/'preservation-tests.log').read_text():raise RuntimeError('Test result')
    if 'frames=768000 nominal_delay_frames=1152' not in (root/'default-flute-verify.log').read_text():raise RuntimeError('Flute result')
    high=root.parent/'pitchfix-high-tolerance-20261031';hr=json.loads((high/'final-review/receipt.json').read_text())
    file_exe=high/'revised-build/Release/QndMitPitchFile.exe'
    # The retained executable/source receipt provides the reuse identity.
    expected='c8183324b0ff33857197785627f19091ce35240a77c067863058963be731b24c'
    if sha(file_exe)!=expected or expected not in json.dumps(hr):raise RuntimeError('Flute executable identity')
    sources=['scripts/Trace-PitchCandidateFirmware.py','scripts/Study-PitchCandidateClock.py',
        'scripts/Replay-PitchCandidateEdges.py','scripts/Analyze-PitchCandidateClock.py',
        'scripts/Prepare-PitchCandidateClockReview.py','docs/pitchfix-candidate-clock-20261031.md']
    for name in sources:
        dest=root/'source'/name;dest.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(repo/name,dest)
    comparison=json.loads((root/'analysis/comparison.json').read_text())
    for name,h in comparison['inputs'].items():
        if sha(root/name)!=h:raise RuntimeError('Analysis input changed')
    records={str(f.relative_to(root)).replace('\\','/'):dict(bytes=f.stat().st_size,sha256=sha(f)) for f in root.rglob('*') if f.is_file()}
    total=sum(e['bytes'] for e in records.values())
    if total>100_000_000 or time.monotonic()-start>60:raise RuntimeError('Budget')
    result=dict(schema=1,date='2026-10-31',status='partial-native-candidate-clock-trace-repair-open',task_id=1334,task_comment=11983,
        sources={name:sha(repo/name) for name in sources},preserved_product=preserved,default_flute_pcm_exact=True,
        flute_frames=768000,tests_passed=True,processing_allocations=0,
        reused_executables={str(exe):sha(exe),str(file_exe):sha(file_exe)},
        preserved_reference_flute_sha256=sha(root.parent/'pitchfix-flute-revision-20261031/history-shifter-v2/output.f32'),
        retained_dry_input_sha256=sha(high/'comparison-v1/analog-dry.f32'),
        replay_rows=sum(json.loads(p.read_text()).get('rows',0) for p in root.glob('*/receipt.json')),
        evidence=records,total_bytes_before_receipt=total,free_bytes=shutil.disk_usage(root).free,seconds=time.monotonic()-start,
        qualification='ARM period producer/average/cent conversion, timer callback chain and coefficient preparation inspected/executed. DSP PCM edge/validity producer and physical oscillator rate unqualified. Apparent 110 Hz matches rejected by full-frequency and startup-gate counterexamples. No production repair admitted.',
        budget=dict(seconds=60,bytes=100_000_000),owner='QnD native candidate/clock',review_after='2026-11-03')
    (root/'receipt.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({k:result[k] for k in ['status','replay_rows','default_flute_pcm_exact','tests_passed','total_bytes_before_receipt','free_bytes']}))
if __name__=='__main__':main()
