"""Reuse first-host inputs and deliver Pitch Fix controls after native warmup."""
import hashlib
import json
import shutil
import sys
from pathlib import Path


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


root=Path(sys.argv[1]).resolve()
base=root/'juce-host-crosscheck-v1'
out=root/'juce-host-crosscheck-v2'
if out.exists():
    raise FileExistsError(out)
if shutil.disk_usage(root).free-60000000<602500000000:
    raise RuntimeError('Free-space floor plus reserve')
plan=json.loads((base/'plan.json').read_text())
for c in plan['cases']:
    c['parameter_events']=[{'frame':0,'overrides':dict(c['overrides'])}]
out.mkdir()
(out/'plan.json').write_text(json.dumps(plan,indent=2)+'\n')
receipt=json.loads((base/'plan-receipt.json').read_text())
receipt.update({'producer_sha256':sha(Path(__file__)),'source_plan_receipt_sha256':sha(base/'plan-receipt.json'),
                'source_plan_sha256':sha(base/'plan.json'),'plan_sha256':sha(out/'plan.json'),
                'method':'Fresh instance, 2 seconds silence, all controls re-sent using public parameter events at frame zero, followed by the original source with initial 0.5 seconds silence.'})
(out/'plan-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(str(out/'plan.json'))
