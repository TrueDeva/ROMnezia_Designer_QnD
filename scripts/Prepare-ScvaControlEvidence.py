"""Rebuild immutable source-coordinate masks from a completed sealed SCVA census."""
from pathlib import Path
import csv,hashlib,json,sys

source,receipt,output=map(Path,sys.argv[1:])
record=json.loads(receipt.read_bytes())
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
assert record['status']=='PASS' and not record['quick']
assert record['writtenRows']==record['rows'] and record['testedRecipes']==record['uniqueRecipes']
assert sha(source)==record['recordsSha256']
assert record['ownerImageSha256']=='117e6aa147a96fbde5e10d2caf16c89965acc1e44235fd245992216cc620bdb1'
assert record['peakThreshold']==1e-5 and record['relativeRmsThreshold']==.01
rows=list(csv.DictReader(source.open(encoding='utf-8',newline='')))
assert len(rows)==record['rows']
prepared={}
for row in rows:
    val=lambda name:int(row[name])
    kind,map_,bank,program,partial,low,high=(val(n) for n in ('kind','map','bank','program','partial','keyLow','keyHigh'))
    assert kind in (0,1) and 0<=map_<256 and 0<=bank<128 and 0<=program<128 and 0<=partial<4 and 0<=low<=high<128
    mask=val('mask');assert 0<=mask<=255 and mask&~val('mappingMask')==0
    key=(1<<40)|(val('record')<<32)|(partial<<8)|low if kind else (map_<<32)|(bank<<24)|(program<<16)|(partial<<8)|low
    probes=[]
    for c in range(8):
        if mask&(1<<c):
            sign,off=val(f'c{c}sign'),val(f'c{c}off')
            assert sign in (-1,1) and off in (4410,22050,882)
            assert float(row[f'c{c}peak'])>1e-5 and float(row[f'c{c}relative'])>.01
            probes.append(sign*{4410:1,22050:2,882:3}[off])
        else:probes.append(0)
    values=(high,val('velocityLow'),val('velocityHigh'),val('note'),val('velocity'),mask,*probes)
    assert 1<=values[1]<=values[2]<=127 and low<=values[3]<=high and values[1]<=values[4]<=values[2]
    if key in prepared:assert prepared[key]==values,('Conflicting factory aliases',key)
    prepared[key]=values
lines=['// Generated response metadata; no owner PCM or executable payload.',
       '// See docs/envelope-controls/scva-control-audit-v0.4.26.md.',
       'inline constexpr double scvaMinimumPeakDelta=1.e-5;',
       'inline constexpr double scvaMinimumRelativeRms=.01;',
       f'inline const std::array<ScvaControlWitness,{len(prepared)}> scvaControlWitnesses{{{{']
previous=None
for key,value in sorted(prepared.items()):
    if previous is not None and previous[0]>>8==key>>8:assert previous[1]<key&255,'Overlapping source regions'
    previous=key,value[0]
    lines.append('  {'+str(key)+'ULL,'+','.join(map(str,value[:6]))+',{'+','.join(map(str,value[6:]))+'}},')
lines.append('}};')
contents='\n'.join(lines)+'\n'
if not output.exists() or output.read_text(encoding='utf-8')!=contents:
    output.write_text(contents,encoding='utf-8')
print('Wrote',len(prepared),'immutable SCVA source-region witnesses;',output.stat().st_size,'bytes')
