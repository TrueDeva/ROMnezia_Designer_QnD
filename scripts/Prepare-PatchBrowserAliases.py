"""Prepare presentation aliases from pinned owner definitions and QnD policy.

No original driver execution, owner payload export, engine redirection or audio
rendering. Research inputs and the retained audit folder are read-only. --check
can consume the current build's ControlProfiles output: metadata fingerprints
and prose are excluded, while every behavioral control/target field is retained.
"""
from pathlib import Path
import argparse, collections, csv, hashlib, importlib.util, io, json, re, struct, sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
SHA = lambda b: hashlib.sha256(b).hexdigest()
def json_sha(value):
    return SHA(json.dumps(value, sort_keys=True, separators=(',', ':')).encode())
def u16(blob, at):
    return struct.unpack_from('<H', blob, at)[0]
def bank_name(pid, source):
    for prefix, label in [('roland.sc55.', 'SC55'), ('roland.scva.', 'SCVA'),
                          ('microsoft.gm98.', 'GM98'), ('roland.vsc32.', 'VSC32'),
                          ('roland.sc88.', 'SC88'), ('roland.mt32.', 'MT-32')]:
        if pid.startswith(prefix): return label
    return source or 'Other'

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--audit-root', type=Path, required=True)
    parser.add_argument('--media-root', type=Path, required=True)
    parser.add_argument('--catalog', type=Path, required=True)
    parser.add_argument('--profiles', type=Path, required=True)
    parser.add_argument('--verification', type=Path, default=ROOT/'docs/envelope-controls/scva-control-qualification-v0.4.26.json')
    parser.add_argument('--source-admission', type=Path,
                        help='Explicit current-source adaptation receipt; does not replace qualification evidence')
    parser.add_argument('--ledger', type=Path, default=ROOT/'docs/browser-v0.4.26-alias-ledger.csv')
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    retained = json.loads((args.audit_root/'manifest.json').read_bytes())
    for entry in retained['outputs']:
        p = args.audit_root/entry['file']
        assert p.stat().st_size == entry['bytes'] and SHA(p.read_bytes()) == entry['sha256'], p
    for entry in retained['method_sources']:
        p = Path(entry['path'])
        assert p.stat().st_size == entry['bytes'] and SHA(p.read_bytes()) == entry['sha256'], p
    audit = json.loads((args.audit_root/'data-audit.json').read_bytes())
    native = json.loads((args.audit_root/'native-scva-results.json').read_bytes())
    assert len(native['results']) == 6
    comparisons = {}
    for result in native['results']:
        assert result['bank'] == 0 and result['note'] == 60 and result['velocity'] == 100 and result['frames'] == 60000
        assert result['dll_sha256'] == '117e6aa147a96fbde5e10d2caf16c89965acc1e44235fd245992216cc620bdb1'
        comparisons[(result['wire_program'], result['map'])] = result['pcm_sha256']
    assert comparisons[(0, 3)] == comparisons[(0, 4)]
    assert comparisons[(43, 3)] == comparisons[(43, 4)]
    assert comparisons[(53, 3)] != comparisons[(53, 4)]
    assert SHA(args.catalog.read_bytes()) == audit['qnd_catalog_sha256']
    for entry in retained['original_inputs']:
        p = args.media_root/entry['file']
        assert p.stat().st_size == entry['bytes'] and SHA(p.read_bytes()) == entry['sha256'], p

    verification = json.loads(args.verification.read_bytes())
    policy_paths = ['src/BackendLibrary.cpp', 'src/PatchLevels.h', 'src/PatchControls.h', 'src/PatchControls.cpp',
                    'src/ScvaMapping.cpp', 'src/ScvaMapping.h', 'src/NativeVscControlEvidence.h',
                    'src/NativeVscControlEvidence.inc', 'src/NativeVscShape.inc', 'src/NativeVscShapeHelpers.inc',
                    'scripts/Prepare-NativeVsc.py', 'scripts/Prepare-Vsc.py']
    if verification.get('schema') == 'qnd.scva-control-qualification.v1':
        policy_paths += ['src/SharedPatchControls.inc','src/ScvaMelodicControls.inc',
                         'src/ScvaDrumControls.inc','src/ScvaControlEvidence.h','src/ScvaControlEvidence.inc',
                         'scripts/Prepare-SharedControls.py','scripts/Prepare-ScvaDrums.py',
                         'scripts/Prepare-ScvaControls.py','scripts/Prepare-PlaybackStorage.py']
    admission = None
    if args.source_admission:
        admission = json.loads(args.source_admission.read_bytes())
        assert admission['schema'] == 'qnd.browser-source-admission.v1'
        assert admission['qualification_sha256'] == SHA(args.verification.read_bytes())
        assert set(admission['source_sha256']) == set(policy_paths)
    for name in policy_paths:
        expected = admission['source_sha256'][name] if admission else verification['source_sha256'][name]
        assert SHA((ROOT/name).read_bytes()) == expected, name
    # Check the original recorded policy report itself when that report is used.
    old_report = next((v for k, v in verification.get('retained_local_outputs', {}).items()
                       if k.endswith('/qnd-control-profiles.json')), None)
    if args.profiles.parent.name == 'build-v0.4.24' and old_report:
        assert SHA(args.profiles.read_bytes()) == old_report['sha256']

    helper = next(Path(x['path']) for x in retained['method_sources'] if x['path'].endswith('unpack_vsc32_banks.py'))
    spec = importlib.util.spec_from_file_location('qnd_browser_vsc_unpack', helper)
    decode = importlib.util.module_from_spec(spec); spec.loader.exec_module(decode)
    vsc = {}
    for name in ('vsc55', 'vsc88', 'vsc88pro'):
        definition, pcm, _ = decode.decode_bank(args.media_root/(name+'.dat'))
        samples = {}
        for index in range((len(definition)-0x56704)//16):
            record = definition[0x56704+index*16:0x56704+(index+1)*16]
            if not any(record): break
            offset = int.from_bytes(record[1:4], 'little'); length = u16(record, 6)
            assert offset+length <= len(pcm)
            samples[index] = SHA(record[:1]+b'\0\0\0'+record[4:]+bytes.fromhex(SHA(pcm[offset:offset+length])))
        tones = []
        for index in range((0x4f1d4-0x34)//216):
            record = definition[0x34+index*216:0x34+(index+1)*216]
            if not any(record): break
            parts = []
            for partial in range(2):
                if not (record[0x12] & (1 << partial)): continue
                p = record[0x20+partial*0x5c:0x20+(partial+1)*0x5c]; zone = u16(p, 2)
                if zone >= 500:
                    parts.append({'invalid_zone': zone, 'bytes': SHA(p)}); continue
                z = definition[0x4f1d4+zone*60:0x4f1d4+(zone+1)*60]
                # Current recovered geometry: +28, sixteen sample words.
                refs = [None if u16(z, at) == 65535 else samples[u16(z, at)] for at in range(28, 60, 2)]
                parts.append({'bytes': SHA(p[:2]+b'\0\0'+p[4:]), 'zone_boundaries': list(z[12:28]), 'samples': refs})
            # Preserve the exact retained audit serialization, including spaces.
            tones.append(SHA(json.dumps({'global_bytes': SHA(record[12:32]), 'parts': parts}, sort_keys=True).encode()))
        coordinates = {}
        for msb in range(128):
            for pc in range(128):
                tone = u16(definition, 0x5c4c4+2*(msb*128+pc))
                if tone != 65535:
                    assert tone < len(tones); coordinates[(msb, pc)] = tones[tone]
        vsc[name] = coordinates

    image = (args.media_root/'SCCore.dll').read_bytes()
    scva = {}
    for tone_map in (3, 4):
        rows = {}
        first = image[0x19f1e30+tone_map]
        if first != 255:
            for msb in range(128):
                second = image[0x19f18b0+first*128+msb]
                if second == 255: continue
                for pc in range(128):
                    reference = u16(image, 0x19f22b0+2*(second*128+pc))
                    if reference < 2363: rows[(msb, pc)] = 'tone:'+str(reference)
                    elif 0x6000 <= reference < 0x6032: rows[(msb, pc)] = 'layer:'+str(reference-0x6000)
        scva[tone_map] = rows

    catalog = list(csv.DictReader(args.catalog.open(encoding='utf-8-sig', newline='')))
    assert len(catalog) == 5180 and len({r['patch_id'] for r in catalog}) == len(catalog)
    trim_text = (ROOT/'src/PatchLevels.h').read_text(encoding='utf-8')
    trim_rows = re.findall(r'^\s*([-+0-9.eE]+)f,?\s*//\s*(\S+)\s*$', trim_text, re.M)
    trims = {pid: struct.unpack('<I', struct.pack('<f', float(value)))[0] for value, pid in trim_rows}
    assert len(trims) == len(catalog) and [pid for _, pid in trim_rows] == [r['patch_id'] for r in catalog]
    profiles = json.loads(args.profiles.read_bytes())
    policies = {}
    control_fields = {'id', 'status', 'canonical', 'minimum', 'maximum', 'original', 'targets'}
    target_fields = {'partial', 'keyLow', 'keyHigh', 'velocityLow', 'velocityHigh', 'originalValues', 'units'}
    for profile in profiles:
        normalized = []
        for control in profile['controls']:
            assert set(control) == control_fields | {'reason', 'mapping', 'behaviour'}
            c = {k: control[k] for k in control_fields if k != 'targets'}
            c['targets'] = []
            for target in control['targets']:
                assert set(target) == target_fields | {'origin'}
                c['targets'].append({k: target[k] for k in target_fields})
            c['targets'].sort(key=lambda t: json.dumps(t, sort_keys=True))
            normalized.append(c)
        policies[profile['patchId']] = json_sha(normalized)

    raw_groups = collections.defaultdict(list); source_identity = {}; rule = {}; exception = {}
    for index, row in enumerate(catalog):
        pid = row['patch_id']; coordinate = (int(row['bank_msb']), int(row['program']))
        if '.drums.' in pid:
            rule[index] = 3; exception[index] = 'drum-kit audit excluded'; continue
        if pid.startswith('roland.vsc32.'):
            name = 'vsc88pro' if '.sc88pro.' in pid else 'vsc88' if '.sc88.' in pid else 'vsc55' if '.sc55.' in pid else None
            identity = vsc.get(name, {}).get(coordinate)
            if identity is not None: source_identity[index] = 'vsc:'+identity; rule[index] = 1
            else: rule[index] = 4; exception[index] = 'unclassified VSC coordinate preserved'; continue
        elif pid.startswith('roland.scva.'):
            tone_map = 4 if '.sc8820-map.' in pid else 3 if '.sc88pro-map.' in pid else None
            identity = scva.get(tone_map, {}).get(coordinate)
            if identity is not None: source_identity[index] = 'scva:'+identity; rule[index] = 2
            else: rule[index] = 4; exception[index] = 'unclassified SCVA coordinate preserved'; continue
        else:
            rule[index] = 0; exception[index] = 'other engine preserved'; continue
        raw_groups[source_identity[index]].append(index)
    for family in ('vsc', 'scva'):
        expected = audit['qnd_melodic_identity_groups'][family]
        groups = [v for k, v in raw_groups.items() if k.startswith(family+':')]
        assert len(groups) == expected['groups'] and sum(map(len, groups)) == expected['rows']

    def preferred(index):
        row = catalog[index]; pid = row['patch_id']
        preferred_source = '.sc88pro.' in pid if pid.startswith('roland.vsc32.') else '.sc8820-map.' in pid
        return (not preferred_source, int(row['bank_msb']), int(row['program']), pid)
    canonical = list(range(len(catalog))); admitted = []
    for identity, members in raw_groups.items():
        partitions = collections.defaultdict(list)
        for index in members:
            pid = catalog[index]['patch_id']
            if pid not in policies or pid not in trims:
                exception[index] = 'missing QnD control/trim classification; preserved'
                rule[index] = 4; continue
            partitions[(policies[pid], trims[pid])].append(index)
        for values in partitions.values():
            target = min(values, key=preferred)
            for index in values: canonical[index] = target
            admitted.append(values)
        if len(partitions) > 1:
            control_split = len({p[0] for p in partitions}) > 1
            trim_split = len({p[1] for p in partitions}) > 1
            reason = 'QnD '+('control policy and trim' if control_split and trim_split else 'control policy' if control_split else 'trim')+' partition preserved'
            for index in members: exception.setdefault(index, reason)
    alias_count = collections.Counter(canonical)
    policy_digest = json_sha({pid: {'control': policies.get(pid), 'trim': trims[pid]} for pid in sorted(trims)})
    generated = ['// Generated by scripts/Prepare-PatchBrowserAliases.py; metadata only.',
        '// Presentation groups do not establish all-controller/mode/native-audio equivalence.',
        f'inline constexpr const char* browserAliasCatalogSHA256 = "{SHA(args.catalog.read_bytes())}";',
        f'inline constexpr const char* browserAliasAuditSHA256 = "{SHA((args.audit_root/"data-audit.json").read_bytes())}";',
        f'inline constexpr const char* browserAliasPolicyDigest = "{policy_digest}";',
        f'inline constexpr std::array<BrowserAliasRecord,{len(catalog)}> browserAliasRecords {{{{']
    for index, row in enumerate(catalog):
        generated.append('    {'+json.dumps(row['patch_id'])+f', {canonical[index]}, 0x{trims[row["patch_id"]]:08x}U, {rule[index]}'+'},')
    generated += ['}};', '']
    inc = '\n'.join(generated)
    ledger = io.StringIO(newline=''); fields = ['catalog_index','patch_id','name','source','bank','bank_msb','bank_lsb','wire_program','source_identity','rule','product_policy_sha256','trim_float_bits','canonical_index','visible_patch_id','alias_count','classification','exception']
    writer = csv.DictWriter(ledger, fieldnames=fields, lineterminator='\n'); writer.writeheader()
    for index, row in enumerate(catalog):
        pid = row['patch_id']; classification = 'audited-admitted' if index in source_identity and rule[index] in (1,2) else 'kit-excluded' if rule[index] == 3 else 'unclassified-preserved' if rule[index] == 4 else 'other-engine-preserved'
        writer.writerow(dict(catalog_index=index,patch_id=pid,name=row['name'],source=row['source'],bank=bank_name(pid,row['source']),bank_msb=row['bank_msb'],bank_lsb=row['bank_lsb'],wire_program=row['program'],source_identity=source_identity.get(index,''),rule=rule[index],product_policy_sha256=policies.get(pid,''),trim_float_bits=f'{trims[pid]:08x}',canonical_index=canonical[index],visible_patch_id=catalog[canonical[index]]['patch_id'],alias_count=alias_count[canonical[index]],classification=classification,exception=exception.get(index,'')))
    outputs = [(ROOT/'src/PatchBrowserAliases.inc',inc),(args.ledger,ledger.getvalue())]
    for path, contents in outputs:
        if args.check: assert path.read_text(encoding='utf-8') == contents, f'Stale alias evidence/policy: {path}'
        else: path.write_text(contents,encoding='utf-8',newline='')
    summary = {'catalog_rows': len(catalog), 'normal_rows': len(alias_count), 'grouped_rows_removed': len(catalog)-len(alias_count),
        'audited_source_groups': len(raw_groups), 'admitted_policy_groups': len(admitted),
        'classified_rows': len(source_identity), 'preserved_rows_outside_source_audit': len(catalog)-len(source_identity),
        'policy_partition_rows': sum('partition preserved' in v for v in exception.values()),
        'policy_partition_source_groups': sum(len({(policies.get(catalog[i]['patch_id']),trims[catalog[i]['patch_id']]) for i in g})>1 for g in raw_groups.values()),
        'normalized_policy_digest': policy_digest, 'control_profiles_sha256': SHA(args.profiles.read_bytes()),
        'canonical_rows_by_bank': dict(collections.Counter(bank_name(catalog[i]['patch_id'],catalog[i]['source']) for i in alias_count)),
        'legacy_scva_canonical_rows': sum(catalog[i]['patch_id'].startswith('roland.scva.sc88pro-map.') and '.drums.' not in catalog[i]['patch_id'] for i in alias_count)}
    print(json.dumps(summary,indent=2))

if __name__ == '__main__': main()
