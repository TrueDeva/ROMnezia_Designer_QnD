"""QnD-only VSC target mapper; upstream checkout stays read-only."""
from pathlib import Path
import sys
root, out = map(Path, sys.argv[1:3])
options = dict(arg.removeprefix("--").split("=",1) for arg in sys.argv[3:])
def candidate(name):
    return options.get(name,"ON").upper() in ("ON","TRUE","1")
out.mkdir(parents=True, exist_ok=True)
header = root / 'include/gehenna/adel/backends/sc88_realtime.h'
text = header.read_text(encoding='utf-8')
anchor = '  std::array<std::uint8_t, 92> vsc32Parameters{};'
assert text.count(anchor) == 1
text = text.replace('#pragma once', '#pragma once\n#include "VscMapping.h"\n#include "ScvaMapping.h"')
text = text.replace('struct SccoreReferenceTables {', 'struct SccoreReferenceTables {\n  qnd::ScvaFilterTables qndScva;')
text = text.replace(anchor, anchor + '\n  const qnd::VscFilterRecipe* qndVscFilter{};')
dest = out / 'include/gehenna/adel/backends/sc88_realtime.h'
dest.parent.mkdir(parents=True, exist_ok=True)
if not dest.exists() or dest.read_text(encoding='utf-8') != text:
    dest.write_text(text, encoding='utf-8')


# Source-native sampler geometry. VSC's end is an interpolation guard and
# exclusive phase boundary; SC/GS DPCM's final delta remains inclusive.
def emit(relative, text):
    dest = out / relative
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not dest.exists() or dest.read_text(encoding='utf-8') != text:
        dest.write_text(text, encoding='utf-8')

text = (root / 'include/gehenna/adel/backends/sc88_dry_voice.h').read_text(encoding='utf-8')
anchor = '  bool absolutePcm{};'
assert text.count(anchor) == 1
text = text.replace(anchor, anchor + '\n  std::size_t qndVscEnd{};\n  std::size_t qndInitialPoint{};')
emit('include/gehenna/adel/backends/sc88_dry_voice.h', text)

text = (root / 'include/gehenna/adel/backends/sc88_dry_articulation.h').read_text(encoding='utf-8')
text = text.replace('{ bypass, lowPass, highPass }', '{ bypass, lowPass, highPass, bandPass, notch }')
emit('include/gehenna/adel/backends/sc88_dry_articulation.h', text)
text = (root / 'src/sc88_dry_articulation.cpp').read_text(encoding='utf-8')
anchor = '  return static_cast<float>(output);'
assert text.count(anchor) == 1
text = text.replace(anchor, '''  if (mode_ == Sc88DryTvfParameters::Mode::bandPass) return static_cast<float>(v1);
  if (mode_ == Sc88DryTvfParameters::Mode::notch)
    return static_cast<float>(v2 - (static_cast<double>(input) - k_ * v1 - v2));
''' + anchor)
emit('sc88_dry_articulation.cpp', text)

text = (root / 'src/sc88_dry_voice.cpp').read_text(encoding='utf-8')
anchor = 'phase_ = direction_ < 0 ? static_cast<double>(wave.points.size() - 1U) : 0.0;'
assert text.count(anchor) == 1
text = text.replace(anchor, 'phase_ = direction_ < 0 ? static_cast<double>(wave.points.size() - 1U)\n'
    '      : static_cast<double>(wave.qndInitialPoint);')
anchor = '  switch (wave_->playbackMode) {'
assert text.count(anchor) == 1
text = text.replace(anchor, '''  if (wave_->qndVscEnd != 0U) {
    const auto end = static_cast<double>(wave_->qndVscEnd);
    if (phase_ >= end) {
      if (wave_->playbackMode == Sc88SamplePlaybackMode::oneShot) {
        active_ = false;
      } else {
        const auto start = static_cast<double>(wave_->loopStartPoint);
        phase_ = start + std::fmod(phase_ - end, end - start);
        enteredLoop_ = sustainPitchActive_ = true;
      }
    }
    return;
  }

''' + anchor)
# A closed DPCM loop returns to its incoming predictor. SCCore can enter
# point zero with a nonzero block-aligned predictor, so zero is not its
# implicit origin. The zero-sum endpoint preserves that exact float value;
# do not add it again on forward wraps or at the ping-pong lower boundary.
# Non-closed loops retain the existing origin policy. No PCM/DC filtering.
anchor = 'const auto beforeLoop = loopStart == 0\n      ? 0.0F'
assert text.count(anchor) == 1
text = text.replace(anchor, '''const auto beforeLoop = loopStart == 0
      ? (wave_->loopDeltaSum == 0 ? wave_->points.back() : 0.0F)''')
anchor = 'const auto beforeSource = source == 0\n        ? 0.0F'
assert text.count(anchor) == 1
text = text.replace(anchor, '''const auto beforeSource = source == 0
        ? (wave_->loopDeltaSum == 0 ? wave_->points.back() : 0.0F)''')
emit('sc88_dry_voice.cpp', text)

# SCCore waves 3575/3576 start INSIDE their loop. Retain the prefix for loop
# playback, but begin the initial traversal at the descriptor's start. The
# block-aligned predictor preamble is native (confirmed by a live oracle).
text = (root / 'src/sccore_reference.cpp').read_text(encoding='utf-8')
text = text.replace('  SccoreReferencePreparation result;', '  SccoreReferencePreparation result;')
anchor = '  for (std::size_t index = 0U; index < result.tables.levelCurve.size(); ++index)'
assert text.count(anchor) == 1
text = text.replace(anchor, '''  result.tables.qndScva = qnd::ScvaFilterTables::readAccepted(image);
#if defined(QND_ENABLE_SCVA_PITCH_LFO_CANDIDATE)
  qnd::ScvaFilterTables::loadPitchLfoTables(image, result.tables.qndScva);
#endif

''' + anchor)
anchor = '  const auto sampleCount = descriptor.dataEnd - descriptor.dataStart;'
assert text.count(anchor) == 1
text = text.replace(anchor, '''  const auto decodeStart = (descriptor.flags & 0x04U) == 0U
      ? std::min(descriptor.dataStart, descriptor.loopPoint) : descriptor.dataStart;
  const auto sampleCount = descriptor.dataEnd - decodeStart;''')
text = text.replace('const auto phase = descriptor.dataStart & 0x1fU;', 'const auto phase = decodeStart & 0x1fU;')
text = text.replace('regionBase + descriptor.dataStart;', 'regionBase + decodeStart;')
text = text.replace('(descriptor.dataStart >> 5U)', '(decodeStart >> 5U)')
text = text.replace('const auto preamble = descriptor.dataStart & ~0x1fU;', 'const auto preamble = decodeStart & ~0x1fU;')
text = text.replace('  wave.rootKey = descriptor.rootKey;', '  wave.rootKey = descriptor.rootKey;\n  wave.qndInitialPoint = descriptor.dataStart - decodeStart;')
text = text.replace('descriptor.loopPoint >= descriptor.dataStart', 'descriptor.loopPoint >= decodeStart')
text = text.replace('descriptor.loopPoint - descriptor.dataStart', 'descriptor.loopPoint - decodeStart')
emit('sccore_reference.cpp', text)
text = (root / 'src/sc88_realtime.cpp').read_text(encoding='utf-8')
anchor = '        : provisionalSc88TvfParameters(\n              partial.forensics, sampleRate_, data1);'
assert text.count(anchor) == 1
text = text.replace(anchor, '''        : partial.source == Sc88DryAlphaSource::sccoreReference
          ? qnd::scvaAcceptedFilterParameters(referenceTables_->qndScva, partial.sccoreParameters, sampleRate_, data1, data2)
          : provisionalSc88TvfParameters(partial.forensics, sampleRate_, data1);''')
anchor = '    const std::uint8_t midiNote) noexcept {\n  const auto& raw = partial.vsc32Parameters;'
assert text.count(anchor) == 1
text = text.replace(anchor, '    const std::uint8_t midiNote, const std::uint8_t velocity) noexcept {\n'
    '  if (partial.qndVscFilter) return qnd::vscFilterParameters(*partial.qndVscFilter,\n'
    '      partial.vsc32Parameters, sampleRate, midiNote, velocity);\n'
    '  const auto& raw = partial.vsc32Parameters;')
anchor = 'vsc32TvfParameters(partial, sampleRate_, data1)'
assert text.count(anchor) == 1
text = text.replace(anchor, 'vsc32TvfParameters(partial, sampleRate_, data1, data2)')
dest = out / 'sc88_realtime.cpp'
if not dest.exists() or dest.read_text(encoding='utf-8') != text:
    dest.write_text(text, encoding='utf-8')
import runpy
runpy.run_path(str(Path(__file__).with_name('Prepare-SharedControls.py')))['prepare'](out)
runpy.run_path(str(Path(__file__).with_name('Prepare-ScvaDrums.py')))['prepare'](out)
if candidate('candidate-tva'):
    runpy.run_path(str(Path(__file__).with_name('Prepare-ScvaMelodicTvaCandidate.py')))['prepare'](out)
if candidate('candidate-lfo'):
    runpy.run_path(str(Path(__file__).with_name('Prepare-ScvaPitchLfoRuntime.py')))['prepare'](out)
runpy.run_path(str(Path(__file__).with_name('Prepare-ScvaCc1Runtime.py')))['prepare'](
    out, root.parents[1] / 'adel')
runpy.run_path(str(Path(__file__).with_name('Prepare-PlaybackStorage.py')))['prepare'](root, out)
runpy.run_path(str(Path(__file__).with_name('Prepare-ScvaControls.py')))['prepare'](out)
runpy.run_path(str(Path(__file__).with_name('Prepare-ScvaVoiceAbort.py')))['prepare'](out)
