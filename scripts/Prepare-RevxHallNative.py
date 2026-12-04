"""Generate owner-local immutable Hall tables and ordered C++ frame source.

No compiler, vendor loader, capture or audio replay is invoked. The installed
module is read only for SHA-verified geometry/time tables. Outputs stay local.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import time

MODULE_SHA = '7aa2bdfee25a2005670cddbff1f8a9d514c7ce334daedec6ba193ea06a0a3860'
RECOVERED_SHA = 'cfdda9037aae997f79641771b3cfb8129ff39412109e44face2a761debf5d377'
RATES = [44100, 48000, 96000]


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--recovered-source', type=Path, required=True)
    ap.add_argument('--module', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--evidence-root', type=Path, help='Pinned local input snapshot; otherwise use read-only research')
    args = ap.parse_args()
    repo = Path(__file__).resolve().parents[1]
    umbrella = repo.parents[1]
    lane = args.evidence_root or umbrella / '10_Research/17_Rev-X-Hall'
    output = args.output.resolve()
    allowed = (umbrella / '90_Outputs/02_Designer_QnD').resolve()
    if not output.is_relative_to(allowed):
        raise RuntimeError('Generated reference data must stay in QnD local outputs')
    if sha(args.recovered_source.read_bytes()) != RECOVERED_SHA:
        raise RuntimeError('Historical candidate source identity not reconciled')
    raw = args.module.read_bytes()
    if sha(raw) != MODULE_SHA:
        raise RuntimeError('Installed reference identity changed')
    started = time.monotonic()
    source_hashes = {}

    def load(name):
        path = lane / (name + '-20261113.json')
        data = path.read_bytes()
        value = json.loads(data)
        if value['module_sha256'] != MODULE_SHA:
            raise RuntimeError('Mapped module mismatch: ' + name)
        source_hashes[path.name] = sha(data)
        return value

    def region(rva, length):
        pe = struct.unpack_from('<I', raw, 0x3c)[0]
        if raw[pe:pe+4] != b'PE\0\0':
            raise RuntimeError('Expected PE image')
        count = struct.unpack_from('<H', raw, pe+6)[0]
        optional = struct.unpack_from('<H', raw, pe+20)[0]
        sections = pe+24+optional
        for i in range(count):
            _, va, size, at = struct.unpack_from('<IIII', raw, sections+i*40+8)
            if va <= rva and rva+length <= va+size:
                data = raw[at+rva-va:at+rva-va+length]
                if len(data) == length:
                    return data
        raise RuntimeError('Unbacked reference table')

    dag = load('core-arithmetic-dag')['frame_transition']
    taps = load('core-tap-map')
    tables = load('dsp-control-tables')
    provenance = load('core-coefficient-provenance')
    reverb = load('reverb-time-coefficients')
    decay = load('decay-coefficients')
    ratio = load('ratio-coefficients')
    geometry = load('multi-tap-geometry')
    pair = load('pair-delay-geometry')['modes'][0]
    noise = tables['input_noise_tables']
    if struct.pack('<128f',*noise['amplitudes_binary32']) != region(int(noise['amplitudes_rva'],16),512):
        raise RuntimeError('Noise amplitude map differs from pinned module')
    if bytes(noise['index_bytes']) != region(int(noise['index_bytes_rva'],16),128):
        raise RuntimeError('Noise index map differs from pinned module')
    decay_mode = decay['modes'][0]
    decay_data = region(int(decay_mode['table_rva'],16),64*20)
    if sha(decay_data) != decay_mode['table_sha256']:
        raise RuntimeError('Decay coefficient source table changed')
    for row, values in enumerate(decay_mode['coefficients_by_decay_plain_row']):
        words = struct.unpack_from('<10h',decay_data,row*20)
        if values != [words[i]/32768.0 for i in (1,2,3,4,6,7,8,9)]:
            raise RuntimeError('Decay coefficient rows differ from pinned module')
    coefficients = [0.] * 184
    fixed = [x for x in provenance['slots'] if x['source'] == 'constructor_fixed_seed']
    if len(fixed) != 56:
        raise RuntimeError('Fixed coefficient ledger changed')
    for row in fixed:
        coefficients[row['index']] = row['binary32_scaled_value']
    groups = provenance['dynamic_control_groups']
    coverage = [x['index'] for x in fixed]
    for value in groups.values():
        coverage.extend(value)
    if sorted(coverage) != list(range(184)):
        raise RuntimeError('Coefficient groups do not cover each slot once')

    declarations = []

    def flatten(x):
        return [v for row in x for v in flatten(row)] if isinstance(x, (list, tuple)) else [x]

    def array(name, kind, values):
        values = flatten(values)
        encoded = [float(x).hex() if kind == 'double' else str(int(x)) for x in values]
        lines = [', '.join(encoded[i:i+8]) for i in range(0, len(encoded), 8)]
        declarations.append(f'inline constexpr std::array<{kind}, {len(values)}> {name} {{{{\n'
                            + ',\n'.join('    '+x for x in lines) + '\n}};\n')

    array('fixedCoefficients', 'double', coefficients)
    array('timeIndices', 'unsigned', reverb['core_parameter_indices_sorted'])
    array('timeRows', 'double', reverb['modes'][0]['coefficient_values_by_row'])
    array('decayIndices', 'unsigned', decay['core_parameter_indices_in_setter_order'])
    array('decayRows', 'double', decay['modes'][0]['coefficients_by_decay_plain_row'])
    for name, key in [('hpf','HPF'), ('lpf','LPF'), ('high','high_ratio'), ('low','low_ratio_low_freq')]:
        array(name+'Indices', 'unsigned', ratio['core_'+key.lower()+'_triples'])
    rate_rows = {r['sample_rate']:r['filters'] for r in ratio['hpf_lpf_by_sample_rate']}
    for name, key, bounds in [('hpf','HPF',(0,52)),('lpf','LPF',(34,60))]:
        rows = []
        for rate in RATES:
            entries = rate_rows[rate][key]
            if [r['plain'] for r in entries] != list(range(bounds[0],bounds[1]+1)):
                raise RuntimeError('Filter row domain changed')
            rows.extend(r['core_triple_binary32'] for r in entries)
        array(name+'Rows','double',rows)
    mode = next(m for m in ratio['modes'] if m['mode'] == 0)
    rates = {r['sample_rate']:r for r in mode['sample_rates']}
    array('highRows','double',[[r['core_triple_binary32'] for r in rates[rate]['high_ratio_rows']] for rate in RATES])
    array('lowRows','double',[[[r['core_triple_binary32'] for r in row] for row in rates[rate]['low_ratio_by_plain_then_low_freq_plain_1_to_59']] for rate in RATES])
    array('mixWords','std::uint16_t',tables['mix_index_10']['lookup_words_unsigned'])
    array('noiseAmplitudes','double',tables['input_noise_tables']['amplitudes_binary32'])
    array('noiseIndices','unsigned',tables['input_noise_tables']['index_bytes'])
    for key, name in [('initial_delay','initialDelay'),('room_a','roomA'),('room_b','roomB'),('decay','geometryDecay')]:
        spec = geometry['tables'][key]
        data = region(int(spec['rva'],16),spec['bytes'])
        if sha(data) != spec['sha256']:
            raise RuntimeError('Geometry table changed: '+key)
        array(name,'std::uint16_t',struct.unpack('<'+'H'*(len(data)//2),data))
    data = region(int(pair['table_rva'],16),pair['table_bytes'])
    if sha(data) != pair['table_sha256']:
        raise RuntimeError('Pair table changed')
    # Use mapped columns explicitly rather than assuming their current order.
    words = struct.unpack('<576H',data)
    array('pairWords','std::uint16_t',[[words[row*18+col] for col in pair['lookup_columns_by_pair']] for row in range(32)])
    array('pairStrides','unsigned',pair['write_base_stride_milliseconds_by_pair'])
    array('pairTaps','unsigned',[g['tap_indices'] for g in taps['groups'][:18]])
    for group, name in zip(taps['groups'][18:],['fiveLeft','fiveRight','fourteenLeft','fourteenRight']):
        array(name,'unsigned',group['tap_indices'])
    array('frequencyHz','double',tables['filter_frequency_hz']['values'])
    strings_path = lane/'controller-string-path-20261115.json'
    strings_raw = strings_path.read_bytes(); strings = json.loads(strings_raw)
    if strings['module_sha256'] != MODULE_SHA:
        raise RuntimeError('Display-map module mismatch')
    source_hashes[strings_path.name] = sha(strings_raw)
    spec = strings['reverb_time_parse_table']
    data = region(int(spec['rva'],16), (spec['active_float32_entries']+len(spec['trailing_float32_padding']))*4)
    if sha(data) != spec['region_sha256']:
        raise RuntimeError('Time display table changed')
    array('timeSeconds','double',struct.unpack_from('<70f',data))
    prefix = '// Owner-local reference data. Do not publish. Generated; no runtime module access.\n#pragma once\n#include <array>\n#include <cstdint>\nnamespace qnd::prepared::revxhall::local {\n'
    data_header = prefix+'\n'.join(declarations)+'}\n'

    stack = list(dag['initial_live_in_stack']); xmm = list(dag['initial_live_in_xmm'])
    if len(stack)!=55 or len(xmm)!=8 or len(dag['nodes'])!=340:
        raise RuntimeError('Frame shape changed')
    slots = {name:i for i,name in enumerate(stack)}
    registers = {name:i+len(stack) for i,name in enumerate(xmm)}

    def expression(label):
        if label.startswith('f:0x'): return 'n_'+label[4:]
        if label.startswith('entry:stack:'): return f'state[{slots[label[12:]]}]'
        if label.startswith('entry:xmm'): return f'state[{registers[label[6:]]}]'
        if label.startswith('parameter:'): return f'parameters[{int(label[10:])}]'
        if label.startswith('read:'): return 'r_'+label[5:]
        if label=='input:left': return 'left'
        if label=='input:right': return 'right'
        if label=='noise_table:left_binary32': return 'leftNoise'
        if label=='noise_table:right_binary32': return 'rightNoise'
        if label=='literal:0xe6a718': return '4.0'
        raise RuntimeError('Unknown frame leaf: '+label)

    events = [(int(n['rva'],16),1,'node',key) for key,n in dag['nodes'].items()]
    for tap in taps['tap_slots']:
        access = tap['associated_ring_accesses']
        if len(access)!=1: raise RuntimeError('Unexpected ring access count')
        events.append((int(access[0]['rva'],16),0,access[0]['direction'],tap['index']))
    events.sort()
    if len(events)!=414:raise RuntimeError('Frame event count changed')
    code = [prefix, 'inline void refreshParameters(double* state,const double* parameters) noexcept {']
    for i,label in enumerate(dag['initial_live_in_stack'].values()):
        if label.startswith('parameter:'):code.append(f'    state[{i}]={expression(label)};')
    code.extend(['}', 'inline std::array<double,2> frame(double* state,double* ring,std::uint32_t cursor,const double* parameters,const std::uint32_t* offsets,double left,double right,double leftNoise,double rightNoise) noexcept {'])
    for _,_,kind,item in events:
        if kind=='read':code.append(f'    const double r_{item}=ring[(cursor+offsets[{item}])&0x3fffff];')
        elif kind=='write':code.append(f'    ring[(cursor+offsets[{item}])&0x3fffff]={expression(dag["ring_write_roots"][str(item)])};')
        elif kind=='node':
            node=dag['nodes'][item];op=node['op']
            if op=='cvtps2pd':rhs=expression(node['source'])
            elif op in ('mulsd','addsd'):rhs=expression(node['left'])+(' * ' if op=='mulsd' else ' + ')+expression(node['right'])
            else:raise RuntimeError('Unknown operation: '+op)
            code.append(f'    const double {expression(item)}={rhs};')
        else:raise RuntimeError('Unknown frame event')
    roots=dag['core_output_roots']
    code.append(f'    const std::array<double,2> output {{{expression(roots["left"])}, {expression(roots["right"])}}};')
    next_state=[expression(dag['live_out_stack'][key]) for key in stack]+[expression(dag['live_out_xmm'][key]) for key in xmm]
    code.append('    const std::array<double,63> next {{'+', '.join(next_state)+'}};')
    code.extend(['    for(unsigned i=0;i<63;++i)state[i]=next[i];','    return output;','}','}'])
    frame_header='\n'.join(code)+'\n'
    total=len(data_header.encode())+len(frame_header.encode())
    if total>2_000_000 or time.monotonic()-started>30:
        raise RuntimeError('Generation budget exceeded')
    output.mkdir(parents=True,exist_ok=True)
    outputs={}
    for name, text in [('RevxHallLocalData.h',data_header),('RevxHallLocalFrame.h',frame_header)]:
        path=output/name; content=text.encode()
        if path.exists() and path.read_bytes()!=content:raise RuntimeError('New output directory required: '+str(path))
        if not path.exists():path.write_bytes(content)
        outputs[name]={'sha256':sha(content),'bytes':len(content)}
    receipt={'schema':1,'status':'source generated only; not compiled or audio-qualified','recovered_candidate_sha256':RECOVERED_SHA,'module_sha256':MODULE_SHA,'generator_sha256':sha(Path(__file__).read_bytes()),'sources':source_hashes,'outputs':outputs,'rates':RATES,'events':len(events),'nodes':len(dag['nodes']),'bytes':total,'scope':'Immutable local tables and ordered C++ frame, not admitted playback. No compiler/native probe/replay invoked.'}
    receipt_path=output/'generation.json'
    if receipt_path.exists() and json.loads(receipt_path.read_text())!=receipt:
        previous=receipt_path.read_bytes(); prior=json.loads(previous)
        for key in ['sources','outputs','module_sha256','recovered_candidate_sha256']:
            if prior[key]!=receipt[key]:raise RuntimeError('Generation inputs changed; use new output directory')
        receipt['reuses_generation_sha256']=sha(previous)
        receipt_path=output/('source-validation-'+receipt['generator_sha256'][:12]+'.json')
    producer=output/('producer-'+receipt['generator_sha256'][:12]+'.py')
    if not producer.exists():producer.write_bytes(Path(__file__).read_bytes())
    if receipt_path.exists() and json.loads(receipt_path.read_text())!=receipt:raise RuntimeError('Preserve existing validation receipt')
    receipt_path.write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({'output':str(output),'bytes':total,'nodes':340,'events':414,'build':False}))


if __name__=='__main__':main()
