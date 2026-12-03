"""Generate the QnD-specific EmuSC realtime variant in the LOCAL build only.
Upstream remains read-only. Exact substitutions fail closed on source drift.
Preserves upstream copyright/license headers. No ROM bytes are written.
"""
import hashlib, pathlib, re, sys
source, destination = map(pathlib.Path, sys.argv[1:3])
destination.mkdir(parents=True, exist_ok=True)
files = {p.name:p.read_text(encoding="utf-8") for p in source.iterdir() if p.suffix in (".h", ".cc")}
def replace(name, old, new):
    assert old in files[name], f"EmuSC source drift: {name}: {old[:90]}"
    files[name] = files[name].replace(old, new)
replace("synth.cc", "#include <unistd.h>", "")
replace("tvf.cc", ", 0, INT16_MAX)", ", 0, (int) INT16_MAX)")
# Decode the verified control bytes in memory for a generated bank.
for name in ("control_rom.h", "control_rom.cc"):
    for parameter in ("romFile", "ifs"):
        files[name] = files[name].replace(f"std::ifstream &{parameter}", f"std::istream &{parameter}")
replace("control_rom.h", "  ControlRom(std::string romPath, std::string cpuRomPath);",
    "  ControlRom(std::string romPath, std::string cpuRomPath);\n"
    "  ControlRom(std::istream &program, std::istream &cpu);")
replace("control_rom.h", "  int _read_lookup_tables_progrom(",
    "  void _load_program(std::istream &romFile);\n"
    "  void _load_cpu(std::istream &romFile);\n"
    "  int _read_lookup_tables_progrom(")
control_code = files["control_rom.cc"]
program_start = control_code.index("  if (_identify_model(romFile))")
program_end = control_code.index("\n  romFile.close();", program_start)
program_read = control_code[program_start:program_end]
cpu_start = control_code.index("  // Verify size (always 32kB", program_end)
cpu_end = control_code.index("\n  romFile.close();", cpu_start)
cpu_read = control_code[cpu_start:cpu_end]
replace("control_rom.cc", program_read, "  _load_program(romFile);\n")
replace("control_rom.cc", cpu_read, "  _load_cpu(romFile);\n")
replace("control_rom.cc", "ControlRom::~ControlRom()", """
ControlRom::ControlRom(std::istream &program, std::istream &cpu)
{
  _load_program(program);
  _load_cpu(cpu);
}

void ControlRom::_load_program(std::istream &romFile)
{
""" + program_read + """}

void ControlRom::_load_cpu(std::istream &romFile)
{
""" + cpu_read.replace(" + romPath", " + _romPath") + """}

ControlRom::~ControlRom()""")
# The setup verifier can supply fitted forward frames without opening wave ROMs.
replace("wave_rom.h", "#include <vector>", "#include <vector>\n#include <filesystem>")
replace("wave_rom.h", "  WaveRom(std::vector<std::string> romPath, ControlRom &ctrlRom);",
    "  WaveRom(std::vector<std::filesystem::path> romPath, ControlRom &ctrlRom);\n"
    "  WaveRom(std::vector<std::vector<float>> frames, ControlRom &ctrlRom);")
replace("wave_rom.cc", "WaveRom::WaveRom(std::vector<std::string> romPath, ControlRom &ctrlRom)",
    "WaveRom::WaveRom(std::vector<std::filesystem::path> romPath, ControlRom &ctrlRom)")
replace("wave_rom.cc", "throw(std::string(\"Unable to open wave ROM file: \") + rp);",
    "throw(std::string(\"Unable to open wave ROM file\"));")
replace("wave_rom.cc", 'std::string("Incorrect file size of Wave ROM file ") + rp +',
    'std::string("Incorrect file size of Wave ROM file") +')
replace("wave_rom.cc", "#include <iostream>", "#include <iostream>\n#include <stdexcept>\n#include <utility>")
reflection = """  if (pingPong && span > 0) {
    const float sL = (loopStart > 0) ? s.samplesF[loopStart - 1] : 0.0f;
    const float sE   = s.samplesF[sampleLen - 1];
    const float sEd  = s.samplesF[sampleLen];
    s.samplesF.push_back(sL + (sEd - sE));

    // Reverse pass: vertical reflection about s[L]: 2*s[L] - s[E-m]
    for (int m = 1; m < span; m++)
      s.samplesF.push_back(2.0f * sL - s.samplesF[sampleLen - m - 1]);

    // Bottom-turn stall value: s[L].
    s.samplesF.push_back(sL);
  }"""
replace("wave_rom.cc", reflection, "  if (pingPong) appendPingPong(s.samplesF, sampleLen, loopStart, span);")
wave_helpers = """namespace {
void appendPingPong(std::vector<float>& samples, int sampleLen, int loopStart, int span)
{
""" + reflection.replace("if (pingPong && span > 0)", "if (span > 0)").replace("s.samplesF", "samples") + """
}
}

WaveRom::WaveRom(std::vector<std::vector<float>> frames, ControlRom& control)
{
  if (frames.size() != static_cast<size_t>(control.numSampleSets()))
    throw std::runtime_error("Generated SC-55 wave count differs from the control table");
  _sampleSets.reserve(frames.size());
  for (size_t index = 0; index < frames.size(); ++index) {
    const auto& sample = control.sample(static_cast<int>(index));
    const int end = sample.sampleLen;
    const int span = sample.loopLen;
    auto& forward = frames[index];
    if (forward.size() != static_cast<size_t>(end) + 1 || span > end)
      throw std::runtime_error("Generated SC-55 wave geometry differs from the control table");
    if (sample.loopMode == 1)
      appendPingPong(forward, end, end - span, span);
    _sampleSets.push_back({std::move(forward)});
  }
}

"""
replace("wave_rom.cc", "namespace EmuSC {", "namespace EmuSC {\n\n" + wave_helpers)
replace("wave_oscillator.h", "_interpolationLUT[3][128] = {", "_interpolationLUT[3][128] = {{")
replace("wave_oscillator.h", "    // c1 (", "  }, {\n    // c1 (")
replace("wave_oscillator.h", "    // c2 (", "  }, {\n    // c2 (")
replace("wave_oscillator.h", "  };\n};", "  }};\n};")
for name in ["note.h","partial.h","pitch.h","tvf.h","tva.h","svf.h","wave_generator.h","wave_oscillator.h"]:
    replace(name,"public:", "public:\n  QND_EMUSC_POOL")
for name in files:
    files[name] = '#include "EmuscRealtime.h"\n' + files[name]
    files[name] = files[name].replace("std::mutex","qndemu::SingleThreadMutex")
    files[name] = files[name].replace("std::list<Note*>","std::vector<Note*>")
    files[name] = files[name].replace("struct std::vector<Note*>","std::vector<Note*>")
    files[name] = files[name].replace("std::rand()", "qndemu::random()").replace("(rand()", "(qndemu::random()")
    # Strip diagnostic stream statements; even a stream flush can lock audio.
    files[name] = re.sub(r"std::(?:cout|cerr)\s*<<.*?;", "(void)0;", files[name], flags=re.S)
replace("synth.cc", "srand (static_cast<unsigned>(time(0)));", "// RNG belongs to this QnD layer.")
replace("part.cc", "_notesMutex = new qndemu::SingleThreadMutex();", "_notesMutex = new qndemu::SingleThreadMutex();\n  _notes.reserve(64);")
replace("part.cc", "Note *n = new Note", "if (_notes.size() >= 64) { _notesMutex->unlock(); return 0; }\n  Note *n = new Note")
replace("note.cc", "_partial[0] = _partial[1] = NULL;", "_LFO1 = NULL;\n  _partial[0] = _partial[1] = NULL;")
replace("note.cc", "instrumentIndex = ctrlRom.variation(toneBank)[toneIndex];",
    "instrumentIndex = qndemu::current->instrumentOverride>=0 ? uint16_t(qndemu::current->instrumentOverride) : ctrlRom.variation(toneBank)[toneIndex];")
# Key release and each pedal are distinct reasons to keep the pitch/TVF/TVA
# envelopes running. The keyed upstream stop overload bypassed its hold test.
replace("note.h", "  void sustain(bool state);", "  void sustain(bool state);\n  void qnd_sostenuto(bool state);")
replace("note.h", "  bool _stopped;", "  bool _stopped;\n  bool _qndSostenuto = false;\n  bool _qndReleaseStarted = false;")
assert files["note.cc"].count("void Note::stop(void)") == 1
assert files["note.cc"].count("void Note::update(void)") == 1
start = files["note.cc"].index("void Note::stop(void)")
end = files["note.cc"].index("void Note::update(void)", start)
assert hashlib.sha256(files["note.cc"][start:end].encode()).hexdigest() == \
    "d6e1b8a53bcf95c17e7983d975086ab7ef18f7e9d8919dd98a613352899131fe", "EmuSC note lifecycle source drift"
replace("note.cc", files["note.cc"][start:end], """void Note::stop(void)
{
  _stopped = true;
  if (_sustain || _qndSostenuto || _qndReleaseStarted) return;
  _qndReleaseStarted = true;
  if (_partial[0]) _partial[0]->stop();
  if (_partial[1]) _partial[1]->stop();
}

void Note::stop(uint8_t key)
{
  if (key == _key) stop();
}

void Note::sustain(bool state)
{
  _sustain = state;
  if (!state && _stopped) stop();
}

void Note::qnd_sostenuto(bool state)
{
  // Only keys down on the pedal's rising edge are captured.
  if (state) {
    if (!_stopped) _qndSostenuto = true;
  } else {
    _qndSostenuto = false;
    if (_stopped) stop();
  }
}

""")
assert files["part.cc"].count("    if (_settings->get_param(PatchParam::RxSostenuto, _id)) {") == 1
assert files["part.cc"].count("\n  } else if (msgId == 67)") == 1
start = files["part.cc"].index("    if (_settings->get_param(PatchParam::RxSostenuto, _id)) {")
end = files["part.cc"].index("\n  } else if (msgId == 67)", start)
assert hashlib.sha256(files["part.cc"][start:end].encode()).hexdigest() == \
    "7e3bc9a870580a6c84cfbfdcea9b1afa66324a5912f6bd3b9fa398bda1b43191", "EmuSC sostenuto source drift"
replace("part.cc", files["part.cc"][start:end], """    if (_settings->get_param(PatchParam::RxSostenuto, _id)) {
      const bool previous = _settings->get_param(PatchParam::Sostenuto, _id) != 0;
      const bool down = value >= 64;
      _settings->set_param(PatchParam::Sostenuto, (uint8_t)down, _id);
      if (previous != down)
        for (auto* n : _notes) n->qnd_sostenuto(down);
    }
""")
replace("part.cc", "    _settings->set_param(PatchParam::Sostenuto, 0, (int8_t) _id);", """    _settings->set_param(PatchParam::Sostenuto, 0, (int8_t) _id);
    for (auto* n : _notes) {
      n->sustain(false);
      n->qnd_sostenuto(false);
    }""")
replace("partial.cc", "_LFO2(NULL),", "_LFO2(NULL),\n    _waveOscillator(NULL),")
replace("partial.cc", "int sampleIndex = _pitch->get_sample_id();", "int sampleIndex = _pitch->get_sample_id();\n  if (sampleIndex == 0xffff) { delete _pitch; _pitch=nullptr; return; }")
replace("partial.cc", "if (_tva->finished())", "if (!_tva || _tva->finished())")
replace("partial.cc", "std::bind(&Partial::first_run_cb, this)", "[this] { first_run_cb(); }")
replace("pitch.cc", 'throw(std::string("Undefined sample"));', "return;")
# Instrument-local portamento state; no cross-instance mutable statics.
for old in ["int Pitch::_portaTargetPitch = 0;", "std::array<int, 28> Pitch::_portaBasePitch = {};", "int Pitch::_pbpIndex = -1;"]:
    replace("pitch.cc", old, "")
for old in ["static int _portaTargetPitch;", "static std::array<int, 28> _portaBasePitch;", "static int _pbpIndex;"]:
    replace("pitch.h", old, "")
for old,new in [("_portaTargetPitch","qndemu::current->portaTarget"),("_portaBasePitch","qndemu::current->portaBase"),("_pbpIndex","qndemu::current->portaIndex")]:
    replace("pitch.cc", old,new)
# Keep float headroom until the shared oversampled output limiter.
for channel in "LR":
    replace("synth.cc", f"std::clamp(_hostSampleBuf{channel}[_hostSampleBufRIndex], -1.0f, 1.0f)", f"_hostSampleBuf{channel}[_hostSampleBufRIndex]")
# Panic must also discard already-rendered samples and resampler history.
replace("synth.h", "void panic(void);", "void panic(void);\n  void qnd_clear_buffer() { _hostSampleBufRIndex=_hostSampleBufWIndex=0; _resampler->qnd_reset(); }")
replace("resampler.h", "void push(float left, float right);", "void push(float left, float right);\n  void qnd_reset() { _readPos=HALF; _writeCount=0; _ringL.fill(0); _ringR.fill(0); }")
# Independently latched note controls and progress-preserving live release.
# Correct the v1.21 firmware target, not an empirical echo-cycle coefficient.
# Boundary receipt: parameter-boundaries-20261011. Native sends remain disabled.
replace("reverb.h", "return std::min(2 * std::clamp(f, 0, 127) + 2, 191);",
        "return std::min(2 * std::clamp(f, 0, 127), 191);")
import runpy
runpy.run_path(str(pathlib.Path(__file__).with_name("Prepare-EmuscControls.py")))["prepare"](files, replace)
for name, contents in files.items():
    target=destination/name
    if not target.exists() or target.read_text(encoding="utf-8")!=contents:
        target.write_text(contents,encoding="utf-8")
config=destination/"config.h"
if not config.exists():config.write_text('#define VERSION "QnD-pinned-realtime"\n',encoding="utf-8")
print("Prepared local EmuSC variant:",len(files),"source files")
