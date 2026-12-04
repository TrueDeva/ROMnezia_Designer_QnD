"""Generate local Munt sources. Preserve upstream notices and immutable research."""
from pathlib import Path
import runpy
import sys
source,destination=map(Path,sys.argv[1:3])
files={p.relative_to(source).as_posix():p.read_bytes() for p in source.rglob('*') if p.is_file() and '.git' not in p.parts}
def replace(name,old,new):
    name='src/'+name
    text=files[name].decode('utf-8').replace('\r\n','\n')
    assert text.count(old)==1, f'Munt source drift {name}: {old[:70]}'
    files[name]=text.replace(old,new).encode('utf-8')
replace('Partial.h','\tPatchCache cachebackup;', '''\tPatchCache cachebackup;
    TimbreParam::PartialParam qndVoiceParam;
    int qndTimbreSlot;
''')
replace('Partial.h','\tvoid startAbort();','\tint qndGetTimbreSlot() const { return qndTimbreSlot; }\n\tvoid qndUpdateRelease(const TimbreParam &timbre);\n\tvoid startAbort();')
replace('Partial.cpp','\tpatchCache = usePatchCache;', '''\tpatchCache = usePatchCache;
    qndVoiceParam=*usePatchCache->partialParam;
    qndTimbreSlot=-1;
    if(ownerPart>=0 && ownerPart<8)
        for(int i=0;i<4;++i)
            if(usePatchCache->partialParam==&synth->mt32ram.timbreTemp[ownerPart].partial[i]) qndTimbreSlot=i;
''')
for old,new in [('tva->reset(part, patchCache->partialParam, rhythmTemp);','tva->reset(part, &qndVoiceParam, rhythmTemp);'),('tvp->reset(part, patchCache->partialParam);','tvp->reset(part, &qndVoiceParam);'),('tvf->reset(patchCache->partialParam, tvp->getBasePitch());','tvf->reset(&qndVoiceParam, tvp->getBasePitch());')]:
    replace('Partial.cpp',old,new)
replace('Partial.cpp','void Partial::startAbort()', '''void Partial::qndUpdateRelease(const TimbreParam &timbre) {
    if(!isActive() || qndTimbreSlot<0 || poly==synth->abortingPoly) return;
    const TimbreParam::PartialParam &p=timbre.partial[qndTimbreSlot];
    if(qndVoiceParam.tva.envTime[4]!=p.tva.envTime[4]) {
        qndVoiceParam.tva.envTime[4]=p.tva.envTime[4];
        tva->qndRetimeRelease(p.tva.envTime[4]);
    }
    if(!isPCM() && qndVoiceParam.tvf.envTime[4]!=p.tvf.envTime[4]) {
        qndVoiceParam.tvf.envTime[4]=p.tvf.envTime[4];
        tvf->qndRetimeRelease(p.tvf.envTime[4]);
    }
}
void Partial::startAbort()''')
for stem,guard,ramp in [('TVA','playing && phase==TVA_PHASE_RELEASE && target==0','ampRamp'),('TVF','phase==PHASE_RELEASE && target==0','cutoffModifierRamp')]:
    replace(stem+'.h','\tvoid startDecay();','\tvoid qndRetimeRelease(Bit8u time);\n\tvoid startDecay();')
    replace(stem+'.cpp','void '+stem+'::startDecay()',f'''void {stem}::qndRetimeRelease(Bit8u time) {{
    if({guard}) {ramp}->qndRetimeRelease(time);
}}
void {stem}::startDecay()''')
replace('LA32Ramp.h','\tBit32u current;', '\tdouble qndIncrement=0, qndTargetIncrement=0;\n\tbool qndSlew=false;\n\tBit32u current;')
replace('LA32Ramp.h','\tvoid reset();','\tvoid qndRetimeRelease(Bit8u time);\n\tvoid reset();')
replace('LA32Ramp.cpp','void LA32Ramp::startRamp(Bit8u target, Bit8u increment) {','void LA32Ramp::startRamp(Bit8u target, Bit8u increment) {\n    qndSlew=false;')
replace('LA32Ramp.cpp','void LA32Ramp::reset() {','void LA32Ramp::reset() {\n    qndSlew=false;')
replace('LA32Ramp.cpp','Bit32u LA32Ramp::nextValue() {', '''void LA32Ramp::qndRetimeRelease(Bit8u time) {
    if(current==0 || largeTarget!=0 || interruptCountdown!=0 || interruptRaised) return;
    // Decode the same native descending rate without restarting its ramp or interrupt.
    const Bit8u increment=time==0 ? 255 : Bit8u(-time);
    const Bit32u expArg=increment & 0x7f;
    Bit32u decoded=8191-exp9[~(expArg<<6)&511];
    decoded<<=expArg>>3; decoded+=64; decoded>>=9; ++decoded;
    const double fadeLimit=current/160.0; // >=5 ms at the native 32 kHz rate.
    qndTargetIncrement=decoded<fadeLimit?decoded:fadeLimit;
    if(qndTargetIncrement<1) qndTargetIncrement=1;
    if(!qndSlew) qndIncrement=largeIncrement;
    if(qndIncrement>fadeLimit) qndIncrement=fadeLimit;
    qndSlew=true; descending=true;
}
Bit32u LA32Ramp::nextValue() {
    if(qndSlew && !interruptCountdown && !interruptRaised) {
        qndIncrement+=(qndTargetIncrement-qndIncrement)*(1.0/64.0);
        largeIncrement=Bit32u(qndIncrement<1?1:qndIncrement);
    }''')
replace('Synth.cpp','''\t\t\tif (parts[i] != NULL) {
\t\t\t\tparts[i]->refresh();
\t\t\t}
\t\t}
\t\tbreak;
\tcase MR_Patches:''','''\t\t\tif (parts[i] != NULL) {
\t\t\t\tparts[i]->refresh();
                for(unsigned int p=0;p<partialCount;++p) {
                    Partial *voice=const_cast<Partial *>(partialManager->getPartial(p));
                    if(voice && voice->getOwnerPart()==int(i)) voice->qndUpdateRelease(mt32ram.timbreTemp[i]);
                }
\t\t\t}
\t\t}
\t\tbreak;
\tcase MR_Patches:''')
# Upstream's process-global rand() assigns different jitter to voices when a
# queued event splits a render span. Isolate the same 0..3 timer perturbation.
replace('TVP.h','\tBit32u timeElapsed;', '\tBit32u timeElapsed;\n\tBit32u qndJitterState=1;')
replace('TVP.cpp','void TVP::reset(const Part *usePart, const TimbreParam::PartialParam *usePartialParam) {',
    'void TVP::reset(const Part *usePart, const TimbreParam::PartialParam *usePartialParam) {\n    qndJitterState=0x4d543332u;\n    qndJitterState=(qndJitterState^Bit32u(partial->getOwnerPart()+1))*16777619u;\n    qndJitterState=(qndJitterState^Bit32u(partial->getPoly()->getKey()))*16777619u;\n    qndJitterState=(qndJitterState^Bit32u(partial->getPoly()->getVelocity()))*16777619u;\n    qndJitterState=(qndJitterState^Bit32u(partial->qndGetTimbreSlot()<0?partial->debugGetPartialNum()+5:partial->qndGetTimbreSlot()+1))*16777619u;')
replace('TVP.cpp','\t\tcounter = NOMINAL_PROCESS_TIMER_PERIOD_SAMPLES + (rand() & 3);',
    '\t\tqndJitterState=qndJitterState*1664525u+1013904223u;\n\t\tcounter = NOMINAL_PROCESS_TIMER_PERIOD_SAMPLES + (qndJitterState >> 30);')
adapter = runpy.run_path(str(Path(__file__).with_name("Prepare-MuntGenerated.py")))
adapter["apply_munt_generated"](replace)
for name,data in files.items():
    target=destination/name
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.exists() or target.read_bytes()!=data: target.write_bytes(data)
print('Prepared local Munt variant:',len(files),'files')
