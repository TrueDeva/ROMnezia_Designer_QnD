"""Generate a private diagnostic in the local output tree, never the plugin.

Preserves the read-only lane harness; owner SCCore and reference WAVs remain
local and unbundled. This executes the original software only for offline audit.
"""
from pathlib import Path
import hashlib
import sys

source, output = map(Path, sys.argv[1:3])
raw = source.read_bytes()
source_hash=hashlib.sha256(raw).hexdigest()
assert source_hash in ('53a9bf8027a7f538e968e32ec14b0f99745b55c3557c1b34dc18469979cabba9',
                       '56705747b29b340cde19483c757a115dca41ced4db6f3b5bd505cd1291ee716f')
text = raw.decode('utf-8')
text = text.replace('argc > 10', 'argc > 12').replace('argc > 11', 'argc > 12')
text = text.replace('seconds > 30.0', 'seconds > 90.0')
text = text.replace('    const auto corePath', '    const int offMode=argc>=11?std::stoi(argv[10]):1;\n    const double pressSeconds=argc>=12?std::stod(argv[11]):.1;\n    if(offMode<1 || offMode>4 || !std::isfinite(pressSeconds) || pressSeconds<0 || pressSeconds>60)throw std::runtime_error("Invalid tail probe");\n    const auto corePath')
text = text.replace('const int midiChannel = argc >= 11 ? std::stoi(argv[10]) : 0;', 'const int midiChannel = 9;')
for a, b in [('0xb0', '0xb9'), ('0xc0', '0xc9'), ('0x90', '0x99'), ('0x80', '0x89')]:
    text = text.replace('core.shortMidi('+a, 'core.shortMidi('+b)
start = text.index('    // Pin per-part fine/coarse tuning')
end = text.index('    if (forensicFilter', start)
text = text[:start] + '    core.shortMidi(0xb9, 94, 0);\n' + text[end:]
text = text.replace('static_cast<std::size_t>(kSampleRate);', 'static_cast<std::size_t>(std::llround(pressSeconds*kSampleRate));')
text = text.replace('if (!noteOnSent && frame >= settleFrames)', 'if (offMode!=4 && !noteOnSent && frame >= settleFrames)')
text = text.replace('if (!noteOffSent && frame >= noteOffFrame)', 'if (offMode!=3 && offMode!=4 && !noteOffSent && frame >= noteOffFrame)')
text = text.replace('core.shortMidi(0x89,', 'core.shortMidi(offMode==2?0x99:0x89,')
text = text.replace('core.shortMidi(channelReleaseStatus,', 'core.shortMidi(offMode==2?channelVoiceStatus:channelReleaseStatus,')
text = text.replace('<< "peak_voices=" << peakVoices', '<< "final_voices=" << core.voices() << "\\n"\n              << "peak_voices=" << peakVoices')
output.mkdir(parents=True, exist_ok=True)
(output/'oracle.cpp').write_text(text, encoding='utf-8')
(output/'source-sha256.txt').write_text(source_hash+'\n',encoding='utf-8')
(output/'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.25)
project(ScvaTailOracle LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
add_executable(ScvaTailOracle oracle.cpp)
target_compile_options(ScvaTailOracle PRIVATE /utf-8)
target_compile_definitions(ScvaTailOracle PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
''', encoding='utf-8')
print('Generated private channel-10 tail oracle; original lane source unchanged')
