"""Keep the research renderer read-only; QnD owns the final output limiter."""
import pathlib,sys
source,destination=map(pathlib.Path,sys.argv[1:3])
text=source.read_text(encoding="utf-8")
def replace(old, new):
    global text
    assert text.count(old) == 1, "GM98 lifecycle source drift"
    text = text.replace(old, new)

replace('#include "gehenna/adel/backends/gm98_backend.h"', '#include "gehenna/adel/backends/gm98_backend.h"\n#include "PatchControls.h"\n#include "Gm98Pitch.h"\n#include "Gm98Volume.h"')
replace('''  const auto timecents = static_cast<double>(scale) / 65536.0;
  return static_cast<float>(std::clamp(
      std::exp2(timecents / 1200.0), 0.0005, 30.0));''', '''  return qnd::gm98::volumeTimeSeconds(scale);''')
replace('  float attackSeconds{0.004F};', '''  // Qualified original-loader defaults; raw parameter-presence flags below
  // stay false so absent fields do not gain Designer controls.
  float attackSeconds{qnd::gm98::volumeTimeSeconds(qnd::gm98::loaderDefaultTimecents)};''')
replace('  float decaySeconds{0.35F};', '  float decaySeconds{qnd::gm98::volumeTimeSeconds(qnd::gm98::loaderDefaultTimecents)};')
replace('  float sustain{0.72F};', '  float sustain{1.0F};')
replace('struct Envelope {', 'struct Envelope {\n  qnd::gm98::PitchParameters qndPitch;')
replace('    if (source != 0U || control != 0U) continue;', '''    qnd::gm98::applyPitchConnection(envelope.qndPitch,source,control,destination,
        readLittle<std::uint16_t>(data,position+6U),scale);
    if (source != 0U || control != 0U) continue;''')
replace('void overlayEnvelope(Envelope& destination, const Envelope& source) noexcept {', '''void overlayEnvelope(Envelope& destination, const Envelope& source) noexcept {
  qnd::gm98::overlayPitchParameters(destination.qndPitch,source.qndPitch);''')
replace('class Gm98Engine final : public EngineInstance {', 'class Gm98Engine final : public EngineInstance, public qnd::PatchControlEngine {')
replace('  void reset() noexcept override {', '#include "Gm98PatchControls.inc"\n\n  void reset() noexcept override {')
replace('    float amplitude', '    double amplitude')
replace('std::min(1.0F, voice.amplitude', 'std::min(1.0, voice.amplitude')
replace('    float attackStep', '    double attackStep')
replace('    float decayStep', '    double decayStep')
replace('    float releaseStep', '    double releaseStep')
replace('  struct Voice {', '''  qnd::PatchShape qndShape_{};
  static float qndEnvelopeGain(float level) noexcept {
    return level<=0 ? 0.f : std::pow(10.f,4.8f*(level-1.f));
  }
  struct Voice {
    qnd::gm98::PitchEnvelope qndPitch;
    double qndEnvelopeLevel=0,qndReleaseStart=0,qndReleaseTarget=0; float qndReleaseBase=.35f;
    bool qndReleaseVerified=false;''')
replace("  void beginRelease(Voice& voice) noexcept {", """  void beginRelease(Voice& voice) noexcept {
    // Releasing a key twice must not restart its TVA tail.
    if (voice.stage == EnvelopeStage::release) return;
    voice.qndPitch.noteOff();""")
replace('      voice.sustainLevel = envelope.sustain;', '''      voice.qndPitch.start(envelope.qndPitch,sampleRate_,note,velocity);
      voice.sustainLevel = envelope.sustain;''')
replace('    std::uint16_t pitchBend{8192U};', '''    std::uint16_t pitchBend{8192U};
    double qndBendRatio{1.0};''')
replace('''      const auto bend = (static_cast<double>(channel.pitchBend) - 8192.0) /
                        8192.0 * 2.0;
      const auto semitones = static_cast<double>(note) - parameters.unityNote +
          bend + static_cast<double>(parameters.fineTune) / 100.0;''', '''      // Keep the source tuning independent of the current wheel position.
      // Live bend must also reach already-held, sustained and releasing notes.
      const auto semitones = static_cast<double>(note) - parameters.unityNote +
          static_cast<double>(parameters.fineTune) / 100.0;''')
replace('      channel.pitchBend = static_cast<std::uint16_t>(data1 | (data2 << 7U));', '''      channel.pitchBend = static_cast<std::uint16_t>(data1 | (data2 << 7U));
      // Preserve the existing two-semitone controller law. Compute once per
      // event, without changing oscillator phase or restarting authored EG2.
      channel.qndBendRatio = std::exp2((static_cast<double>(channel.pitchBend) -
          8192.0) / 8192.0 * 2.0 / 12.0);''')
replace('    voice.phase += voice.increment;', '    voice.phase += voice.increment * channels_[voice.channel].qndBendRatio * voice.qndPitch.nextRatio();')
replace('    voice.releaseStep = voice.amplitude /', '''    // Win98 EG1 decay/release progress in normalized attenuation, not linear
    // amplitude. The mapped attack-table/gain composition is approximately
    // linear amplitude; native table/scheduler parity is not claimed here.
    voice.qndEnvelopeLevel=voice.amplitude>0 ? std::clamp(1.0+std::log10(voice.amplitude)/4.8,0.,1.) : 0.f;
    voice.qndReleaseStart=voice.qndEnvelopeLevel;
    voice.releaseStep =''')
replace('std::max(1.0F, voice.releaseSeconds * static_cast<float>(sampleRate_));\n    if (voice.amplitude <= 0.0F) voice.active = false;', '''qnd::gm98::volumeReleaseStep(voice.qndEnvelopeLevel,
        voice.releaseSeconds,sampleRate_,voice.qndReleaseVerified);
    voice.qndReleaseTarget=voice.releaseStep;
    if (voice.amplitude <= 0.0F) voice.active = false;''')
replace('      voice.sustainLevel = envelope.sustain;', '''      voice.qndReleaseVerified=envelope.releaseSet;
      voice.qndReleaseBase=envelope.releaseSeconds;
      if(envelope.attackSet) envelope.attackSeconds=static_cast<float>(qnd::shapeTime(envelope.attackSeconds,qndShape_[qnd::PatchControl::tvaAttack]));
      if(envelope.decaySet) envelope.decaySeconds=static_cast<float>(qnd::shapeTime(envelope.decaySeconds,qndShape_[qnd::PatchControl::tvaDecay]));
      if(envelope.releaseSet) envelope.releaseSeconds=static_cast<float>(qnd::shapeTime(envelope.releaseSeconds,qndShape_[qnd::PatchControl::tvaRelease]));
      voice.sustainLevel = envelope.sustain;''')
replace('if (source.attackSet) destination.attackSeconds = source.attackSeconds;', 'if (source.attackSet) { destination.attackSeconds = source.attackSeconds; destination.attackSet=true; }')
replace('if (source.decaySet) destination.decaySeconds = source.decaySeconds;', 'if (source.decaySet) { destination.decaySeconds = source.decaySeconds; destination.decaySet=true; }')
replace('if (source.releaseSet) destination.releaseSeconds = source.releaseSeconds;', 'if (source.releaseSet) { destination.releaseSeconds = source.releaseSeconds; destination.releaseSet=true; }')
replace('if (source.sustainSet) destination.sustain = source.sustain;', 'if (source.sustainSet) { destination.sustain = source.sustain; destination.sustainSet=true; }')
replace('''      voice.decayStep = (1.0F - voice.sustainLevel) /
          std::max(1.0F, envelope.decaySeconds * static_cast<float>(sampleRate_));''', '''      voice.decayStep = qnd::gm98::volumeDecayStep(voice.sustainLevel,
          envelope.decaySeconds,sampleRate_,envelope.decaySet && envelope.sustainSet);''')
replace('        if (voice.amplitude >= 1.0F) voice.stage = EnvelopeStage::decay;', '        if (voice.amplitude >= 1.0F) { voice.stage = EnvelopeStage::decay; voice.qndEnvelopeLevel=1.f; }')
replace('''        voice.amplitude = std::max(voice.sustainLevel,
                                   voice.amplitude - voice.decayStep);
        if (voice.amplitude <= voice.sustainLevel)''', '''        voice.qndEnvelopeLevel = std::max(double(voice.sustainLevel),
                                   voice.qndEnvelopeLevel - voice.decayStep);
        voice.amplitude=qndEnvelopeGain(voice.qndEnvelopeLevel);
        if (voice.qndEnvelopeLevel <= voice.sustainLevel)''')
replace('''        voice.amplitude = std::max(0.0F, voice.amplitude - voice.releaseStep);
        if (voice.amplitude <= 0.0F) voice.active = false;''', '''        if(voice.releaseStep!=voice.qndReleaseTarget)
          voice.releaseStep+=(voice.qndReleaseTarget-voice.releaseStep)*static_cast<float>(1.0-std::exp(-1.0/(sampleRate_*.002)));
        voice.qndEnvelopeLevel = std::max(0.0, voice.qndEnvelopeLevel - voice.releaseStep);
        voice.amplitude=qndEnvelopeGain(voice.qndEnvelopeLevel);
        if (voice.qndEnvelopeLevel <= 0.0F) voice.active = false;''')
replace("        case 121U: channel = {}; break;", """        case 121U:
          channel = {};
          // Resetting Hold1 must release notes whose keys already came up.
          for (auto& voice : voices_)
            if (voice.active && voice.channel == channelIndex && voice.keyReleased)
              beginRelease(voice);
          break;""")
for channel in ("left","right"):
    before=f"    {channel} = std::tanh({channel});"
    assert text.count(before)==1,"GM98 source drift"
    text=text.replace(before,f"    // QnD retains {channel} floating-point headroom for output protection.")
replace('#include "Gm98Volume.h"', '#include "Gm98Volume.h"\n#include "Gm98GeneratedBank.h"')
replace('DlsBank parseDls(const std::span<const std::byte> data) {',
        'DlsBank parseDls(const std::span<const std::byte> data, bool controlsOnly=false) {')
replace('    decoded.points.resize(count);',
        '''    if (controlsOnly) {
      if (count != 0)
        throw std::runtime_error("Generated GM98 controls contain PCM.");
      bank.waves.push_back(std::move(decoded));
      continue;
    }
    decoded.points.resize(count);''')
replace('} // namespace gehenna::adel::backends',
        '#include "Gm98GeneratedBank.inc"\n\n} // namespace gehenna::adel::backends')
destination.parent.mkdir(parents=True,exist_ok=True)
if not destination.exists() or destination.read_text(encoding="utf-8")!=text:
    destination.write_text(text,encoding="utf-8")
