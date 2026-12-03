"""Intersect SCVA Designer edits with immutable qualified region witnesses.

This final build-local pass changes admission only. Original parameter maps,
envelope/filter equations, source notices and read-only research stay intact.
"""
def prepare(out):
    def edit(name,fn):
        path=out/name;old=path.read_text(encoding='utf-8');new=fn(old)
        if new!=old:path.write_text(new,encoding='utf-8')
    def replace(text,old,new):
        assert text.count(old)==1,('SCVA witness source drift',old[:100],text.count(old))
        return text.replace(old,new)
    def header(text):
        text=replace(text,'#include "PatchControls.h"','#include "PatchControls.h"\n#include "ScvaControlEvidence.h"')
        text=replace(text,'  static bool qndFilterKnown(',
            '  qnd::PatchControlProfile qndScvaMelodicControlProfile(const Sc88DryAlphaPatch&) const;\n  static bool qndFilterKnown(')
        return replace(text,'    unsigned qndDrumControls{};',
            '    unsigned qndScvaControls{255};\n    unsigned qndDrumControls{};')
    edit('include/gehenna/adel/backends/sc88_realtime.h',header)
    def runtime(text):
        anchor='    voice.qndDrumControls=drum?qndScvaDrumControls(*drum,partial):0;'
        text=replace(text,anchor,anchor+'''
    const bool qndScvaPatch=std::any_of(patch->partials.begin(),patch->partials.begin()+patch->partialCount,
        [](const auto& p){return p.source==Sc88DryAlphaSource::sccoreReference;});
    voice.qndScvaControls=partial.source==Sc88DryAlphaSource::sccoreReference
        ? qnd::scvaControlMask(drum
            ? qnd::scvaKitControlKey(qndDrumKit_->record,unsigned(partialIndex),data1)
            : qnd::scvaMelodicControlKey(unsigned(patch->toneMap),patch->bankMsb,
                patch->program,unsigned(partialIndex),data1),partial.sccoreParameters) : qndScvaPatch?0U:255U;
    if(partial.source==Sc88DryAlphaSource::sccoreReference && partial.sccoreParameters[0x47]!=0)
        voice.qndScvaControls&=~(1U<<5);
    if(drum)voice.qndDrumControls&=voice.qndScvaControls;
    auto qndEffectiveShape=qndShape_;
    for(unsigned c=0;c<8;++c)if(!(voice.qndScvaControls&(1U<<c)))qndEffectiveShape.values[c]=0;
''')
        begin=text.index('    if(qndFilterKnown(partial) &&')
        end=text.index('    if (!voice.tva.configure(sampleRate_, tva) ||',begin)
        region=text[begin:end]
        assert region.count('qndShape_.values')==10,region.count('qndShape_.values')
        text=text[:begin]+region.replace('qndShape_.values','qndEffectiveShape.values')+text[end:]
        text=replace(text,'    if(drum && voice.qndVolumeRelease)tva.stageSeconds[4]=std::max(.004,tva.stageSeconds[4]);',
            '    if(drum && (qndScvaDrumControls(*drum,partial)&(1U<<2)))tva.stageSeconds[4]=std::max(.004,tva.stageSeconds[4]);')
        return replace(text,'    voice.qndVolumeRelease=drum?bool(voice.qndDrumControls&(1u<<2)):qndTvaReleaseKnown(partial);',
            '    voice.qndVolumeRelease=(voice.qndScvaControls&(1U<<2)) && (drum?bool(voice.qndDrumControls&(1u<<2)):qndTvaReleaseKnown(partial));')
    edit('sc88_realtime.cpp',runtime)
