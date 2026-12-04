"""Repeat the two noise seeds that changed target admission, with fresh controls."""
import csv
import hashlib
import json
import shutil
import sys
from pathlib import Path


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


root=Path(sys.argv[1]).resolve()
base=root/'juce-host-noise-replay-v3'
out=root/'juce-host-seed-repeat-v4'
if out.exists():
    raise FileExistsError(out)
if shutil.disk_usage(root).free-50000000<602500000000:
    raise RuntimeError('Free-space floor plus bounded repeat reserve')
with (base/'analysis/metrics.csv').open() as f:
    rows=list(csv.DictReader(f))
seeds=sorted({int(r['preconditioning_seed']) for r in rows if r['preconditioning_seed'] and r['settle_ms']})
if len(seeds)!=2:
    raise ValueError('Expected exactly two settled seeds from the qualified replay')
original=json.loads((base/'plan.json').read_text())['cases'][0]
cases=[]
for i,seed in enumerate([None,None,seeds[0],seeds[0],seeds[1],seeds[1]]):
    case=json.loads(json.dumps(original))
    case['id']=f't099-g20-r{i+1:02d}'
    if seed is not None:
        case['preconditioning_seed']=seed
    cases.append(case)
out.mkdir()
(out/'plan.json').write_text(json.dumps({'cases':cases},indent=2)+'\n')
receipt=json.loads((base/'plan-receipt.json').read_text())
receipt.update({'producer_sha256':sha(Path(__file__)),'source_plan_receipt_sha256':sha(base/'plan-receipt.json'),
                'plan_sha256':sha(out/'plan.json'),'selected_seeds':seeds,
                'source_metrics_sha256':sha(base/'analysis/metrics.csv'),
                'method':'Two repeats of each settled seeded prelude and two unprimed controls; identical public post-warmup controls and source.',
                'budgets':{'cases':6,'maximum_run_bytes':50000000,'seconds':600,'free_floor_plus_reserve':602500000000}})
(out/'plan-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(str(out/'plan.json'))
