"""Build-local compact SC88/SCVA playback storage; research stays read-only."""
from pathlib import Path

def prepare(root, out):
    def edit(relative, operation):
        path=out/relative
        original=path.read_text(encoding='utf-8')
        changed=operation(original)
        if changed != original:
            path.write_text(changed,encoding='utf-8')
    def replace(text, old, new, count=1):
        assert text.count(old)==count, ('Playback storage source drift',old[:90],text.count(old))
        return text.replace(old,new)
    def voice_header(text):
        text=replace(text,'#include <vector>','#include <vector>\n#include <stdexcept>\n#include <utility>')
        text=replace(text,'[[nodiscard]] Sc88PreparedDryWave prepareSc88DryWave(',
                     '#include "QndPlaybackWave.inc"\n\n[[nodiscard]] Sc88PreparedDryWave prepareSc88DryWave(')
        start=text.index('  [[nodiscard]] bool start(const Sc88PreparedDryWave& wave,')
        end=text.index('  void setDynamicPitchRatio',start)
        original=text[start:end]
        wrappers=''
        for wave in ('Sc88PreparedDryWave','QndPlaybackWave'):
            declaration=original.replace('Sc88PreparedDryWave',wave).rstrip().removesuffix(';')
            wrappers+=declaration+' {\n    return start(QndPlaybackWaveView(wave), velocity, initialPhaseIncrement,\n      sustainPhaseIncrement, interpolation, kernel);\n  }\n'
        text=text[:start]+wrappers+original.replace('Sc88PreparedDryWave','QndPlaybackWaveView')+text[end:]
        text=replace(text,'  const Sc88PreparedDryWave* wave_{};','  QndPlaybackWaveView wave_{};')
        return text
    edit('include/gehenna/adel/backends/sc88_dry_voice.h',voice_header)
    def voice_source(text):
        text=replace(text,'bool Sc88DryVoice::start(const Sc88PreparedDryWave& wave,',
                          'bool Sc88DryVoice::start(const QndPlaybackWaveView& wave,')
        text=replace(text,'  wave_ = &wave;','  wave_ = wave;')
        text=replace(text,'  wave_ = nullptr;','  wave_ = {};')
        assert text.count('wave_ == nullptr')==3
        return text.replace('wave_ == nullptr','!wave_.valid()').replace('wave_->','wave_.')
    edit('sc88_dry_voice.cpp',voice_source)
    def engine_header(text):
        start=text.index('  Sc88DryAlphaEngine(std::span<const Sc88PreparedDryWave>')
        end=text.index('  ~Sc88DryAlphaEngine()',start)
        rich=text[start:end]
        borrowed=rich[rich.index('  Sc88DryAlphaEngine(',1):].replace('Sc88PreparedDryWave','QndPlaybackWaveView')
        text=text[:start]+rich+rich.replace('Sc88PreparedDryWave','QndPlaybackWave')+borrowed+text[end:]
        text=replace(text,'  std::span<const Sc88PreparedDryWave> waves_;',
            '  std::vector<QndPlaybackWaveView> qndDiagnosticWaves_;\n  std::span<const QndPlaybackWave> waves_;\n'
            '  std::span<const QndPlaybackWaveView> qndBorrowedWaves_;\n'
            '  std::size_t qndWaveCount() const noexcept {\n'
            '    return waves_.size() + qndDiagnosticWaves_.size() + qndBorrowedWaves_.size();\n  }\n'
            '  QndPlaybackWaveView qndWave(std::size_t index) const noexcept {\n'
            '    if (!waves_.empty()) return QndPlaybackWaveView(waves_[index]);\n'
            '    return qndBorrowedWaves_.empty() ? qndDiagnosticWaves_[index] : qndBorrowedWaves_[index];\n  }')
        return text
    edit('include/gehenna/adel/backends/sc88_realtime.h',engine_header)
    def engine_source(text):
        start=text.index('Sc88DryAlphaEngine::Sc88DryAlphaEngine(')
        end=text.index('#include "ScvaDrumControls.inc"',start)
        compact=text[start:end].replace('Sc88PreparedDryWave','QndPlaybackWave')
        borrowed=compact[compact.index('Sc88DryAlphaEngine::Sc88DryAlphaEngine(',1):]
        borrowed=replace(borrowed,'std::span<const QndPlaybackWave> waves,',
                                  'std::span<const QndPlaybackWaveView> waves,')
        borrowed=replace(borrowed,'  : waves_(waves), patches_(patches), interpolationKernel_(&interpolationKernel),',
                                  '  : qndBorrowedWaves_(waves), patches_(patches), interpolationKernel_(&interpolationKernel),')
        rich=text[start:end]
        rich=replace(rich,'  : waves_(waves), patches_(patches), interpolationKernel_(&interpolationKernel),',
            '  : qndDiagnosticWaves_(borrowQndWaveViews(waves)),\n    patches_(patches), interpolationKernel_(&interpolationKernel),')
        text=text[:start]+rich+compact+borrowed+text[end:]
        text=replace(text,'binding.waveIndex >= waves_.size()',
                          'binding.waveIndex >= qndWaveCount()')
        text=replace(text,'voice.wave.start(waves_[binding.waveIndex], 127U,',
                          'voice.wave.start(qndWave(binding.waveIndex), 127U,')
        return text
    edit('sc88_realtime.cpp',engine_source)
    text=(root/'src/sc88_backend.cpp').read_text(encoding='utf-8')
    start=text.index('class Sc88Model final')
    end=text.index('const Sc88MultisampleRecord* resolveMultisample(',start)
    text=text[:start]+text[start:end].replace('Sc88PreparedDryWave','QndPlaybackWave')+text[end:]
    text=replace(text,'        std::move(waves), std::move(patches));',
                     '        freezeQndWaves(std::move(waves)), std::move(patches));')
    dest=out/'sc88_backend.cpp'
    if not dest.exists() or dest.read_text(encoding='utf-8')!=text:
        dest.write_text(text,encoding='utf-8')
