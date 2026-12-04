"""Extract hash-qualified numerical Attack and gain words for isolated tests."""
from pathlib import Path
import hashlib
import json
import re
import struct
import sys
from RecordedEvidencePaths import resolve_recorded_path

source, output = map(Path, sys.argv[1:3])
owning_root = Path(sys.argv[3]) if len(sys.argv) > 3 else source.resolve().parents[1]
receipt = source / 'evidence/env90/canonical-dmsynth-gm98-tva-live-tables-20261018.json'
raw = receipt.read_bytes()
if hashlib.sha256(raw).hexdigest() != '4f4dfc0e18b8e6e562364014d778a0a76de33427285b8ffcbe749dbf22148f7a':
    raise SystemExit('Env90 native table receipt identity changed')
values = json.loads(raw)['attack_table']['values']
if len(values) != 201 or hashlib.sha256(struct.pack('<201h', *values)).hexdigest() != '50d31dda630b47e6b731a56342dac4936d0df39503ea5b2a04ce224e159d65ea':
    raise SystemExit('Env90 attack table words changed')
text = '// Captured numerical test metadata only; not DLL or bank payload.\n#pragma once\n#include <array>\n#include <cstdint>\n'
text += 'inline constexpr std::array<std::int16_t,201> env90AttackCurve{{\n'
for i in range(0, 201, 12):
    text += '  ' + ','.join(map(str, values[i:i+12])) + ',\n'
text += '}};\n'

# Reopen the two original native debugger observations. A generated exponential
# approximation is not a substitute for these captured integer words.
gain_receipt = source / 'evidence/env20/program36-first-divergence-gain-lane-20261023.json'
gain_raw = gain_receipt.read_bytes()
if hashlib.sha256(gain_raw).hexdigest() != '0e69b3c293d488493f8e90863357a00e60b486509c461bb419b3e3c68515722d':
    raise SystemExit('Env90 captured gain receipt identity changed')
comparison = json.loads(gain_raw)['comparison']['cvoice_gain_path']['full_gain_table_comparison']
if not (comparison['arrays_equal'] and comparison['entry_count'] == 1001 and
        comparison['index_range'] == [-1000, 0]):
    raise SystemExit('Env90 captured gain receipt scope changed')
dependencies = [receipt, gain_receipt]
captured = []
for name, engine in [('env20x86_log', '20'), ('env90_log', '90')]:
    ref = comparison[name]
    log = resolve_recorded_path(ref['path'], owning_root)
    raw_log = log.read_bytes()
    if hashlib.sha256(raw_log).hexdigest() != ref['sha256']:
        raise SystemExit('Env90 gain capture identity changed: ' + name)
    marker = 'ENV' + engine + '_VOLUME_TABLE_INDEX_MINUS_1000_TO_0'
    section = raw_log.decode('utf-8').split('\n' + marker + '\n', 1)
    if len(section) != 2:
        # Debugger logs may preserve CRLF.
        section = raw_log.decode('utf-8').replace('\r\n', '\n').split('\n' + marker + '\n', 1)
    if len(section) != 2:
        raise SystemExit('Env90 gain capture marker missing: ' + name)
    words, next_address = [], None
    for line in section[1].split('0:000>', 1)[0].splitlines():
        fields = line.split()
        if not (2 <= len(fields) <= 5 and all(re.fullmatch('[0-9a-fA-F]{8}', f) for f in fields)):
            continue
        address = int(fields[0], 16)
        if next_address is not None and address != next_address:
            raise SystemExit('Env90 gain capture has a noncontiguous table')
        words.extend(int(f, 16) for f in fields[1:])
        next_address = address + 4 * (len(fields) - 1)
    if len(words) != 1001 or hashlib.sha256(struct.pack('<1001I', *words)).hexdigest() != 'dd53a0ff339ff4570419842e36394718da04d5faf43dad7ef6a89acc0271de9e':
        raise SystemExit('Env90 captured gain words changed')
    captured.append(words)
    dependencies.append(log)
if captured[0] != captured[1]:
    raise SystemExit('Native gain captures disagree')
text += 'inline constexpr std::array<std::int32_t,1001> env90CapturedGainTable{{\n'
for i in range(0, 1001, 12):
    text += '  ' + ','.join(map(str, captured[1][i:i+12])) + ',\n'
text += '}};\n'
output.parent.mkdir(parents=True, exist_ok=True)
output.write_bytes(text.encode('utf-8'))
output.with_suffix('.inputs.cmake').write_text('set(QND_ENV90_TVA_INPUTS\n' + ''.join(
    '  "' + p.as_posix() + '"\n' for p in dependencies) + ')\n', encoding='utf-8')
