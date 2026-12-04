"""Generate numerical test metadata from the bounded native observations.

No ROM, waveform or emulator implementation is copied. Run at build preparation,
never on an audio thread. The original evidence receipts remain unchanged.
"""
import hashlib
import json
from pathlib import Path
import sys


def prepare(root, destination):
    def load(name, expected):
        raw = (root / 'docs' / name).read_bytes()
        if hashlib.sha256(raw).hexdigest() != expected:
            raise ValueError('SC-55 native reference identity changed: ' + name)
        return json.loads(raw)

    bass = load('sc55-synthbass2-native-2026-10-28.json',
                '896041274860679e7d920c7a3b26b60c21ac86c8403663b7f47b82d4b85943b6')
    ceiling = load('sc55-pitch-ceiling-native-2026-10-28.json',
                   'dc5bf36ca38e7bcf9304dbe732aa99f9a603136b9f90dbe654a535ab990e8f04')
    rows = sorted(bass['native_qnd_matches'], key=lambda r: (r['note'], r['partial']))
    assert len(rows) == 26 and len({r['note'] for r in rows}) == 13
    assert all(r['note'] <= 120 for r in rows)
    assert all(r['native_initial'] == r['qnd_initial'] and
               r['native_settled'] == r['qnd_settled'] for r in rows)
    lines = ['// Numerical observations only; no ROM or audio payload.',
             '// Source: docs/sc55-{synthbass2,pitch-ceiling}-native-2026-10-28.json',
             '#pragma once', '#include <array>', 'namespace sc55NativeReference {',
             'struct Bass { int note,partial,sample,address,length,loop,initial,settled; };',
             'inline constexpr std::array<Bass,26> bass{{']
    for r in rows:
        values = [r[k] for k in ('note', 'partial', 'sample', 'source_address',
                                 'sample_length', 'loop_length_word', 'native_initial', 'native_settled')]
        lines.append('  {' + ','.join(map(str, values)) + '},')
    lines += ['}};', 'struct Ceiling { int instrument,note,word; };',
              'inline constexpr std::array<Ceiling,14> ceilings{{']
    for join in ceiling['source_joins']:
        for note, word in sorted(ceiling['boundary_words'].items(), key=lambda p: int(p[0])):
            lines.append(f'  {{{join["instrument"]},{note},{word}}},')
    lines += ['}};', '}']
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(('\n'.join(lines) + '\n').encode('utf-8'))


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit('usage: Prepare-Sc55NativeFindings.py <qnd-source> <header-output>')
    prepare(Path(sys.argv[1]), Path(sys.argv[2]))
