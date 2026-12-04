"""Extract bounded native route observations for isolated arithmetic tests.

This consumes retained metadata only. It neither runs the original engine nor
copies bank, DLL or audio bytes. The generated header is a build output.
"""
from pathlib import Path
import hashlib
import json
import struct
import sys
from RecordedEvidencePaths import resolve_recorded_path


def checked_json(path, digest):
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest() != digest:
        raise SystemExit('Env90 route input identity changed: ' + path.name)
    return json.loads(raw)


def require(condition, reason):
    if not condition:
        raise SystemExit('Env90 route fixture rejected: ' + reason)


source, output = map(Path, sys.argv[1:3])
owning_root = Path(sys.argv[3]) if len(sys.argv) > 3 else source.resolve().parents[1]
tables_path = source / 'evidence/env90/canonical-dmsynth-gm98-tva-live-tables-20261018.json'
tables = checked_json(tables_path,
    '4f4dfc0e18b8e6e562364014d778a0a76de33427285b8ffcbe749dbf22148f7a')
# The v1 summary's native_route_on_duration was a prediction. Consume the
# reviewed v3 observations through the frozen correction receipt instead.
# Never rewrite the original research records or promote predictions to data.
correction_path = source / ('worktrees/env90-manual-capture-wavpack-20261029/'
    'evidence/env90/canonical-dmsynth-gm98-tva-decay-measurement-reference-correction-20261029-v1.json')
correction = checked_json(correction_path,
    '8e517791bb47223d3ea6862f345916f12983b67f5e291f53e2741a72004376a5')
surface_pin = correction['local_source_correction']['integrated_audit']
surface_path = resolve_recorded_path(surface_pin['path'], owning_root)
require(surface_pin['sha256'] ==
        'df56528c0cfab65258f6e866df15530533f05af73e2728f0c89146fc63262279',
        'corrected observation identity')
audit = checked_json(surface_path, surface_pin['sha256'])
require(audit['surface_count'] == 18 and not audit['historical_win98_audio_parity'],
        'observation scope')
table_words = {}
for name, count, digest in (
    ('T', 201, '060d37f2365fe5cfcb8a8908ad77c428208ab65c3111f0cfc4ad37dbefe79f02'),
    ('S', 97, tables['ratio_tables']['S']['sha256'])):
    words = tables['ratio_tables'][name]['values']
    require(len(words) == count and all(type(x) is int and 0 <= x <= 0xffffffff for x in words),
            'ratio table domain')
    require(hashlib.sha256(struct.pack('<' + str(count) + 'I', *words)).hexdigest() == digest,
            'ratio table words')
    table_words[name] = words

surfaces, witnesses, dependencies = [], [], [tables_path, correction_path, surface_path]
stages = {'attack': 0, 'decay': 1}
for index, surface in enumerate(audit['surfaces']):
    receipt_path = resolve_recorded_path(surface['source_surface']['path'], owning_root)
    receipt = checked_json(receipt_path, surface['source_surface']['sha256'])
    dependencies.append(receipt_path)
    stage = surface['stage']
    require(stage in stages and receipt['native_capture_performed'] and
            not receipt['historical_win98_audio_parity'], 'native receipt scope')
    require(receipt['patch_encoded'] == surface['identity']['patch_encoded'] and
            receipt['region_index_source_order'] == surface['identity']['region_index_source_order'] and
            receipt['stage'] == stage and receipt['route'] == surface['route'] and
            receipt['route_scale_high_word'] == surface['route_scale_high_word'],
            'source identity or route mismatch')
    if stage == 'attack':
        base = receipt['base_stage_samples_truncated']
        sustain = 0
        expected_axis = list(range(1, 128))
        actual_axis = [r['velocity'] for r in surface['note_velocity_duration_pairs']]
        require(all(r['note'] == receipt['selected_note'] for r in surface['note_velocity_duration_pairs']),
                'Attack fixed-key scope')
    else:
        base = receipt['original_stage_samples_before_sustain']
        sustain = receipt['sustain_level_0_to_1000']
        require(receipt['decay_base_samples_after_sustain'] == base * (1000-sustain) // 1000,
                'legacy predicted excursion field')
        expected_axis = list(range(receipt['region_key_range'][0], receipt['region_key_range'][1] + 1))
        actual_axis = [r['note'] for r in surface['note_velocity_duration_pairs']]
        require(all(r['velocity'] == receipt['selected_velocity'] for r in surface['note_velocity_duration_pairs']),
                'Decay fixed-velocity scope')
    require(actual_axis == expected_axis and type(base) is int and 0 <= base <= 0xffffffff and
            type(sustain) is int and 0 <= sustain <= 1000, 'surface span or duration domain')
    surfaces.append((surface['identity']['patch_encoded'],
                     surface['identity']['region_index_source_order'], stages[stage],
                     surface['route_scale_high_word'], base, sustain, len(actual_axis)))
    for row in surface['note_velocity_duration_pairs']:
        require(row['repeat_count'] == 2 and row['pcm_repeat_match'] and
                0 <= row['note'] <= 127 and 1 <= row['velocity'] <= 127,
                'native witness domain or repeat')
        # Stage-qualified observed values are mandatory; there is intentionally
        # no fallback to native_route_on_duration or a predicted duration.
        duration = row['observed_initialized_' + stage + '_duration_samples']
        require(type(duration) is int and duration >= 0, 'observed duration domain')
        original_rows = [r for r in receipt['note_velocity_duration_pairs']
                         if (r['note'], r['velocity']) == (row['note'], row['velocity'])]
        require(len(original_rows) == 1 and
                all(original_rows[0][key] == row[key] for key in
                    ('helper_input', 'helper_return', 'repeat_count', 'pcm_repeat_match')),
                'source point or helper mismatch')
        captures = [r for r in receipt['captures']
                    if (r['note'], r['velocity']) == (row['note'], row['velocity'])]
        require(len(captures) == 2 and {r['repeat'] for r in captures} == {1, 2} and
                all(r['initialized_' + stage + '_duration_samples'] == duration
                    for r in captures), 'observed repeats differ')
        witnesses.append((index, row['note'], row['velocity'], row['helper_input'],
                          row['helper_return'], duration))
require(len(surfaces) == 18 and len(witnesses) == 1784, 'bounded witness count')

text = '''// Generated numerical observations only; no runtime or media payload.
// 18 exact region/stage surfaces; current-host original-code execution.
// Durations use observed initialized state, never the old predicted summary.
// One input axis only, not broad bounds/coupling, live or historical parity.
#pragma once
#include <array>
#include <cstdint>
namespace env90_routes {
struct Surface {
    std::uint32_t patch, region, stage;
    std::int32_t scale;
    std::uint64_t baseFrames;
    std::uint32_t sustain, witnessCount;
};
struct Witness {
    std::uint32_t surface, note, velocity;
    std::int32_t helperInput, helperReturn;
    std::uint64_t duration;
};
'''
for name, words in table_words.items():
    text += 'inline constexpr std::array<std::uint32_t,' + str(len(words)) + '> ' + name + '{{\n'
    for i in range(0, len(words), 12):
        text += '  ' + ','.join(map(str, words[i:i+12])) + ',\n'
    text += '}};\n'
for name, kind, rows in (('surfaces', 'Surface', surfaces), ('witnesses', 'Witness', witnesses)):
    text += 'inline constexpr std::array<' + kind + ',' + str(len(rows)) + '> ' + name + '{{\n'
    for row in rows:
        text += '  {' + ','.join(map(str, row)) + '},\n'
    text += '}};\n'
text += '} // namespace env90_routes\n'
output.parent.mkdir(parents=True, exist_ok=True)
if not output.exists() or output.read_text(encoding='utf-8') != text:
    output.write_text(text, encoding='utf-8', newline='\n')
# Let CMake notice a changed/missing retained observation receipt on rebuild.
depfile = output.with_suffix('.inputs.cmake')
depfile.write_text('set(QND_ENV90_ROUTE_INPUTS\n' + ''.join(
    '  "' + str(p).replace('\\', '/') + '"\n' for p in dependencies) + ')\n',
    encoding='utf-8', newline='\n')
print('Env90 route fixtures: 18 surfaces, 1784 observed points with two repeats; no live admission')
