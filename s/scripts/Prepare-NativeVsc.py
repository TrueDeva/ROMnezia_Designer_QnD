"""Hash-pinned, ABI-isolated native VSC dependency; never edit the input lane.

Only generated C++ namespace/include names, the reviewed tone-header LFO
selector correction and explicit Designer extensions are changed. Owner media
is neither read nor copied by this transformation.
"""
from pathlib import Path
import hashlib
import json
import runpy
import sys

root = Path(sys.argv[1]).resolve()
options = sys.argv[3:]
if options not in ([], ["--without-shadowed-tables"], ["--owner-voice-tables"]):
    raise SystemExit("Expected --without-shadowed-tables or --owner-voice-tables")
owner_voice_tables = "--owner-voice-tables" in options
without_shadowed_tables = bool(options)
shadowed_tables = {"vsc32_native_program_map.inc", "vsc32_native_tvf_gain_tables.inc"}
driver_transform = runpy.run_path(str(Path(__file__).with_name("Prepare-NativeVscDriverTables.py")))
excluded_tables = shadowed_tables.copy() if without_shadowed_tables else set()
if owner_voice_tables:
    excluded_tables.update(driver_transform["TABLE_FILES"])
common = root / 'engine/adel'
vsc = root / 'engine/backends/vsc32'
inputs = [common / 'CMakeLists.txt', vsc / 'CMakeLists.txt']
for base in (common, vsc):
    inputs.extend(p for directory in ('include', 'src') for p in (base / directory).rglob('*')
                  if p.is_file() and p.suffix in ('.h', '.cpp', '.inc')
                  and p.name not in ('adel_vsc32_backend.h', 'adel_vsc32_backend.cpp'))
inputs.extend(p for p in (vsc / 'data/native-tables').glob('*.inc')
              if p.name not in excluded_tables)
inputs.sort(key=lambda p: p.relative_to(root).as_posix())
def runtime_input(path, data):
    return driver_transform["strip_inline_payload"](path, data) if owner_voice_tables else data


raw_inputs = [p.read_bytes() for p in inputs]
records = [{'path': p.relative_to(root).as_posix(),
            'sha256': hashlib.sha256(runtime_input(p.relative_to(root).as_posix(), data)).hexdigest()}
           for p, data in zip(inputs, raw_inputs, strict=True)]
digest = hashlib.sha256(''.join(r['path'] + '\n' + r['sha256'] + '\n'
                                for r in records).encode()).hexdigest()
if sys.argv[2] == '--print-pin':
    print(digest)
    sys.exit(0)
out = Path(sys.argv[2]).resolve()
qnd = Path(__file__).resolve().parent.parent
generated_path = Path(__file__).with_name("Prepare-NativeVscGenerated.py")
transforms = runpy.run_path(str(generated_path))
prepare_generated = transforms["transform"]
omit_shadowed_tables = transforms["omit_shadowed_tables"]
pin = json.loads((qnd / 'config/native-vsc32-inputs.json').read_text(encoding='utf-8'))
variant = ('owner-voice-tables' if owner_voice_tables else
           'without-shadowed-tables' if without_shadowed_tables else 'full')
pin_key = {'owner-voice-tables': 'input_tree_owner_voice_tables_sha256',
           'without-shadowed-tables': 'input_tree_without_shadowed_tables_sha256',
           'full': 'input_tree_sha256'}[variant]
if digest != pin[pin_key]:
    raise SystemExit('Native VSC inputs changed; review the source fixes and repin explicitly. '
                     f'Expected {pin[pin_key]}, found {digest}')
if any((out / 'vsc32/data/native-tables' / name).exists() for name in excluded_tables):
    raise SystemExit("Choose a fresh native output for the source without fallback tables")

def emit(relative, text):
    target = out / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    data = text if isinstance(text, bytes) else text.encode('utf-8')
    if not target.exists() or target.read_bytes() != data:
        target.write_bytes(data)
    return hashlib.sha256(data).hexdigest()

def replace_once(text, anchor, replacement, count=1):
    if text.count(anchor) != count:
        raise SystemExit(f'Native Designer hook drift: {anchor!r}')
    return text.replace(anchor, replacement)

outputs = []
for source, record in zip(inputs, records):
    if source.name == 'CMakeLists.txt':
        continue
    base, lane = (common, 'adel') if source.is_relative_to(common) else (vsc, 'vsc32')
    relative = source.relative_to(base).as_posix()
    relative = relative.replace('include/gehenna/adel/', 'include/qnd_vsc32_native/adel/')
    if relative.startswith('data/native-tables/'):
        raw = source.read_bytes()
        if b'gehenna::adel' in raw or b'gehenna/adel/' in raw:
            raise SystemExit('A frozen table unexpectedly requires namespace transformation')
        target_path = lane + '/' + relative
        outputs.append({'source': record['path'], 'generated': target_path,
                        'sha256': emit(target_path, raw), 'byte_identical': True})
        continue
    text = runtime_input(record['path'], source.read_bytes()).decode('utf-8')
    text = text.replace('\r\n', '\n').replace('gehenna::adel', 'qnd_vsc32_native::adel')
    text = text.replace('gehenna/adel/', 'qnd_vsc32_native/adel/')
    if source.name == 'vsc32_waveset.cpp':
        # ADB90 consumes tone-header +10/+11 for the admitted LFO interval
        # and fade. The frozen decoder populated only duplicate partial fields,
        # leaving the actual tone fields read by playback at zero. Repair the
        # generated product seam; preserve the frozen source and raw selectors.
        anchor = '    tone.lfoPhaseSource = std::to_integer<std::uint8_t>(record[0x0fU]);'
        text = replace_once(text, anchor, anchor + '\n'
                            '    tone.lfoIntervalSource = std::to_integer<std::uint8_t>(record[0x10U]);\n'
                            '    tone.lfoFadeSource = std::to_integer<std::uint8_t>(record[0x11U]);')
    elif source.name == 'vsc32_realtime.h':
        # Old opaque snapshots persist the erroneously zero-derived LFO fade
        # step and interval. Reject them; product program schema5 is unchanged.
        text = replace_once(text, 'kStateVersion = 18U;', 'kStateVersion = 0x8015U;')
        anchor = '  void selectProfile(Vsc32Profile profile) noexcept;'
        text = replace_once(text, anchor, anchor + '\n  // QnD-only relative edits; Original is an exact native bypass.\n'
                            '  void setDesignerShape(const std::array<float, 8U>& shape) noexcept;')
        anchor = '    std::array<float, 5U> pitchEnvelopeLevels{};'
        text = replace_once(text, anchor, anchor + '\n'
                            '    std::array<std::uint16_t, 5U> designerTvaOriginal{};\n'
                            '    std::array<std::uint16_t, 5U> designerTvfOriginal{};\n'
                            '    float designerCutoffAmount{};', count=2)
        anchor = '    Vsc32Profile profile{Vsc32Profile::sc88pro};'
        text = replace_once(text, anchor, anchor + '\n    std::array<float, 8U> designerShape{};')
        anchor = '  std::span<const Vsc32PreparedBank> banks_;'
        text = replace_once(text, anchor, '  std::array<float, 8U> designerShape_{};\n' + anchor)
    elif source.name == 'vsc32_realtime.cpp':
        text = '#include "NativeVscControlEvidence.h"\n' + text
        anchor = '    target.pitchEnvelopeLevels = source.pitchEnvelopeLevels;'
        text = replace_once(text, anchor, anchor + '\n'
                            '    target.designerTvaOriginal = source.designerTvaOriginal;\n'
                            '    target.designerTvfOriginal = source.designerTvfOriginal;\n'
                            '    target.designerCutoffAmount = source.designerCutoffAmount;', count=2)
        # The isolated opaque snapshot also carries the Designer extension.
        text = replace_once(text, '  blob->profile = profile_;',
                            '  blob->profile = profile_;\n  blob->designerShape = designerShape_;')
        text = replace_once(text, '  profile_ = blob->profile;',
                            '  profile_ = blob->profile;\n  designerShape_ = blob->designerShape;')
        text = replace_once(text, '  // Voice contains the full scalar TVA/TVF/effect recipe.',
                            '  for (const auto amount : blob->designerShape)\n'
                            '    if (!std::isfinite(amount) || amount < -1.0F || amount > 1.0F)\n'
                            '      return StateStatus::incompatibleState;\n\n'
                            '  // Voice contains the full scalar TVA/TVF/effect recipe.')
        text = replace_once(text, '        !std::isfinite(source.tvfBaseCutoffDomain))',
                            '        !std::isfinite(source.tvfBaseCutoffDomain) ||\n'
                            '        !std::isfinite(source.designerCutoffAmount) ||\n'
                            '        source.designerCutoffAmount < -1.0F ||\n'
                            '        source.designerCutoffAmount > 1.0F)')
        anchor = '  std::array<float, 5U> linearSteps{};'
        text = replace_once(text, anchor, '  voice.designerTvaOriginal = parameters.durations;\n'
                            '  designerShapeDurations(parameters.durations, designerEligibleShape(\n'
                            '      unsigned(voice.bank->profile), voice.toneIndex, voice.drumVoice ? 2U : voice.partialIndex, designerShape_), 0U);\n' + anchor)
        anchor = '          voice.tvfEnvelopeState = vsc32NativeTvfEnvelopeConfigure(\n              *durations, voice.tvf.levelFloats);'
        text = replace_once(text, anchor, '          voice.designerTvfOriginal = *durations;\n'
                            '          auto shapedDurations = *durations;\n'
                            '          designerShapeDurations(shapedDurations, designerEligibleShape(\n'
                            '              unsigned(voice.bank->profile), voice.toneIndex, voice.drumVoice ? 2U : voice.partialIndex, designerShape_), 3U);\n'
                            '          voice.tvfEnvelopeState = vsc32NativeTvfEnvelopeConfigure(\n'
                            '              shapedDurations, voice.tvf.levelFloats);')
        text = replace_once(text, '        const auto rawCutoff = voice.tvfBaseCutoffDomain;',
                            '        voice.designerCutoffAmount = designerEligibleShape(unsigned(voice.bank->profile),\n'
                            '            voice.toneIndex, voice.drumVoice ? 2U : voice.partialIndex, designerShape_)[6U];\n'
                            '        const auto rawCutoff = voice.tvfBaseCutoffDomain;')
        text = text.replace('nativeExponent(*bank, rawCutoff)',
                            'nativeExponent(*bank, designerCutoff(rawCutoff, voice.designerCutoffAmount))')
        # Both first-quantum and subsequent coefficient joins use the same
        # relative cutoff, never accumulate it into the recovered base lane.
        text = text.replace('nativeExponent(*voice.bank, cutoffDomain)',
                            'nativeExponent(*voice.bank, designerCutoff(cutoffDomain, voice.designerCutoffAmount))')
        text = replace_once(text, 'nativeExponent(*voice.bank, domain)',
                            'nativeExponent(*voice.bank, designerCutoff(domain, voice.designerCutoffAmount))')
        text = replace_once(text, 'namespace qnd_vsc32_native::adel::backends {',
                            'namespace qnd_vsc32_native::adel::backends {\n#include "designer_shape_helpers.inc"')
        anchor = '} // namespace qnd_vsc32_native::adel::backends'
        text = replace_once(text, anchor, '#include "designer_shape.inc"\n' + anchor)
    if lane == 'vsc32':
        text = prepare_generated(relative, text, owner_voice_tables=owner_voice_tables)
        if without_shadowed_tables:
            text = omit_shadowed_tables(relative, text)
        text = driver_transform["transform"](relative, text, replace_once, owner_voice_tables)
    target_path = lane + '/' + relative
    outputs.append({'source': record['path'], 'generated': target_path,
                    'sha256': emit(target_path, text)})

# Test-only untouched renderer. It shares immutable helper contracts, but its
# realtime class and factory have distinct symbols and NO Designer hooks.
# This is a reference for integration consistency, not the original VSC binary.
for name in ('vsc32_realtime.h', 'vsc32_backend.h',
             'vsc32_realtime.cpp', 'vsc32_backend.cpp'):
    folder = 'include/gehenna/adel/backends' if name.endswith('.h') else 'src'
    reference_input = vsc / folder / name
    text = runtime_input(reference_input.relative_to(root).as_posix(), reference_input.read_bytes()).decode('utf-8')
    text = text.replace('\r\n', '\n')
    text = text.replace('gehenna::adel', 'qnd_vsc32_native::adel')
    text = text.replace('gehenna/adel/', 'qnd_vsc32_native/adel/')
    text = text.replace('Vsc32DryEngine', 'Vsc32ReferenceEngine')
    text = text.replace('vsc32MaximumVoices', 'vsc32ReferenceMaximumVoices')
    text = text.replace('vsc32MissingSample', 'vsc32ReferenceMissingSample')
    text = text.replace('createVsc32Backend', 'createVsc32ReferenceBackend')
    text = text.replace('vsc32_realtime.h', 'vsc32_reference_realtime.h')
    text = text.replace('vsc32_backend.h', 'vsc32_reference_backend.h')
    if without_shadowed_tables and name.endswith('.cpp'):
        text = omit_shadowed_tables('src/' + name, text)
    reference = name.replace('vsc32_', 'vsc32_reference_', 1)
    text = driver_transform["transform"](reference, text, replace_once, owner_voice_tables)
    prefix = 'vsc32/include/qnd_vsc32_native/adel/backends/' if name.endswith('.h') else 'vsc32/src/'
    outputs.append({'source': (vsc / folder / name).relative_to(root).as_posix(),
                    'generated': prefix + reference, 'sha256': emit(prefix + reference, text),
                    'transform': 'namespace/include/class/factory identifiers only; no Designer hooks'})

for name, leaf in (('NativeVscShapeHelpers.inc', 'designer_shape_helpers.inc'),
                   ('NativeVscShape.inc', 'designer_shape.inc'),
                   ('NativeVscSnapshotPadding.inc', 'snapshot_padding.inc')):
    generated = 'vsc32/src/' + leaf
    outputs.append({'source': 'qnd/src/' + name, 'generated': generated,
                    'sha256': emit(generated, (qnd / 'src' / name).read_text(encoding='utf-8'))})
for name, header in (("NativeVscGeneratedPcm.h", "vsc32_generated_pcm.h"),
                     ("NativeVscGeneratedTvf.h", "vsc32_generated_tvf.h"),
                     ("NativeVscDriverVoiceTables.h", "vsc32_driver_voice_tables.h"),
                     ("NativeVscDriverSystemTables.h", "vsc32_driver_system_tables.h")):
    generated = "vsc32/include/qnd_vsc32_native/adel/backends/" + header
    outputs.append({"source": "qnd/src/" + name, "generated": generated,
                    "sha256": emit(generated, (qnd / "src" / name).read_bytes())})
common_cmake = (common / 'CMakeLists.txt').read_text(encoding='utf-8').split('if(BUILD_TESTING)')[0]
common_cmake = common_cmake.replace('romnezia_adel', 'qnd_native_adel')
common_cmake = common_cmake.replace('gehenna::adel', 'qnd_vsc32_native::adel')
outputs.append({'source': 'engine/adel/CMakeLists.txt', 'generated': 'adel/CMakeLists.txt',
                'sha256': emit('adel/CMakeLists.txt', common_cmake)})
native_cmake = '''# Generated from pinned production inputs; no C ABI symbol collisions.
file(GLOB native_tables CONFIGURE_DEPENDS "data/native-tables/*.inc")
foreach(table IN LISTS native_tables)
  get_filename_component(name "${table}" NAME)
  configure_file("${table}" "${CMAKE_CURRENT_BINARY_DIR}/generated/${name}" COPYONLY)
endforeach()
add_library(qnd_native_vsc32 STATIC
  src/vsc32_backend.cpp src/vsc32_controllers.cpp src/vsc32_effects.cpp
  src/vsc32_realtime.cpp src/vsc32_voice.cpp src/vsc32_waveset.cpp)
add_library(qnd_vsc32_native::adel_vsc32 ALIAS qnd_native_vsc32)
target_include_directories(qnd_native_vsc32 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(qnd_native_vsc32 PUBLIC qnd_vsc32_native::adel)
set_target_properties(qnd_native_vsc32 PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(qnd_native_vsc32_reference STATIC
  src/vsc32_reference_backend.cpp src/vsc32_reference_realtime.cpp)
target_link_libraries(qnd_native_vsc32_reference PUBLIC qnd_native_vsc32)
target_include_directories(qnd_native_vsc32_reference PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
'''
if owner_voice_tables:
    native_cmake += "target_compile_definitions(qnd_native_vsc32 PUBLIC QND_VSC_OWNER_VOICE_TABLES=1)\n"
outputs.append({'source': 'qnd/scripts/Prepare-NativeVsc.py', 'generated': 'vsc32/CMakeLists.txt',
                'sha256': emit('vsc32/CMakeLists.txt', native_cmake)})
for source, raw in zip(inputs, raw_inputs, strict=True):
    if source.read_bytes() != raw:
        raise SystemExit('Native source changed while preparing snapshot: ' + source.relative_to(root).as_posix())
emit('transform-receipt.json', json.dumps({'schema': 1,
     'transformation': 'Designer isolated native snapshot v1',
     'recipe_sha256': hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
     'input_tree_sha256': digest, 'inputs': records, 'outputs': outputs,
     **({'input_variant': variant} if without_shadowed_tables else {}),
     'namespace': 'qnd_vsc32_native::adel',
     'extensions': ['independent Designer TVA/TVF durations and live release',
                    'relative native cutoff-domain edit; no guessed resonance',
                    'reviewed raw tone-header LFO interval/fade decoding',
                    'opaque native snapshot 0x8015 rejects pre-correction clocks',
                    'generated-only Virtual Bank PCM, wide TVF and cache-bound snapshot 0x8016',
                    'immutable driver voice and system tables from verified owner media'],
     'owner_payloads': False}, indent=2) + '\n')
print(f'Pinned native VSC: {len(inputs)} inputs, ABI-isolated namespace, {digest}')
