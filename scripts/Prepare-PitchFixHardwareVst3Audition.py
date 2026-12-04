"""Make small, hash-bound listening previews from retained PitchFix witnesses only."""
import argparse
import csv
import hashlib
import json
import shutil
import time
from datetime import datetime, timezone
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.io import wavfile

FS = 48000
FLOOR = 600_000_000_000
BUDGET = 50_000_000


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    root, out = args.root.resolve(), args.output.resolve()
    if out.exists():
        raise FileExistsError(out)
    if out.parent != root.parent:
        raise ValueError('Keep audition under the registered QnD output root')
    if shutil.disk_usage(root).free - BUDGET < FLOOR:
        raise RuntimeError('Free-space floor')
    started = time.monotonic()
    freeze_path = root / 'hardware-freeze.json'
    native_path = root / 'native-captured-cold-v2/receipt.json'
    ledger_path = root / 'native-difference-ledger-v1/differences.csv'
    freeze = json.loads(freeze_path.read_text())
    native = json.loads(native_path.read_text())
    if freeze['status'] != 'frozen_verified' or native['status'] != 'completed':
        raise ValueError('Incomplete parent observations')
    if sha(freeze_path) != native['freeze_sha256']:
        raise ValueError('Parent binding mismatch')
    ledger = list(csv.DictReader(ledger_path.open(newline='')))
    hardware_pins = {Path(f['path']): f for f in freeze['files']}
    selections = [(100, 95, [110, 440]), (50, 100, [110]), (80, 80, [440])]
    out.mkdir()
    report = {
        'schema': 'romnezia.pitchfix.hardware-vst3-audition.v1',
        'created_utc': datetime.now(timezone.utc).isoformat(),
        'producer_sha256': sha(Path(__file__)),
        'parents': {str(p): sha(p) for p in [freeze_path, native_path, ledger_path]},
        'budgets': {'seconds': 120, 'new_bytes': BUDGET, 'free_floor': FLOOR},
        'sample_rate': FS,
        'method': 'Retained hardware Input 1 mono; retained VST3 channel 0. Hardware fixed 1719-frame alignment. VST3 gain /10 reverses declared comparison gain. No fitted wet lag, EQ, denoising, pitch change, resampling, compression or time stretch.',
        'history_limit': 'Continuous hardware session versus qualified fresh software instance, +20 dB software input convention; equivalent hardware detector gain/history is not established.',
        'cases': [], 'outputs': [],
        'owner': 'QnD PitchFix listening comparison',
        'review_after': '2026-11-04',
        'retention': 'Derived audition scratch; preserve original captures, parent observations, producer and manifest. Owner review required before expiry/cleanup.',
    }
    guide = ['PitchFix hardware / VST3 listening comparison',
             'Every frequency group plays Hardware, VST3, Hardware, VST3.',
             'The companion split WAV puts hardware on the left and VST3 on the right.',
             'Both versions use the same original-time excerpt and constant RMS matching.',
             '5 ms endpoint fades and 350 ms silent separators are presentation only.',
             'Hardware session history and cold software history differ. These are selected differences, not typical-error estimates.', '']

    def write_audio(name, audio):
        if time.monotonic() - started > 120:
            raise RuntimeError('Runtime budget')
        if shutil.disk_usage(out).free - audio.size * 3 - 8192 < FLOOR:
            raise RuntimeError('Free-space floor before write')
        path = out / name
        if path.exists() or not np.isfinite(audio).all() or np.max(np.abs(audio)) >= .9:
            raise ValueError('Output safety/overwrite gate')
        sf.write(path, audio, FS, subtype='PCM_24')
        check, fs = sf.read(path, dtype='float64', always_2d=False)
        if fs != FS or check.shape != audio.shape or np.max(np.abs(check-audio)) > 2**-23 + 1e-12:
            raise ValueError('PCM round-trip mismatch')
        report['outputs'].append({'file': name, 'sha256': sha(path),
                                  'bytes': path.stat().st_size,
                                  'seconds': len(audio)/FS,
                                  'peak_dbfs': float(20*np.log10(np.max(np.abs(check))))})
        if sum(p.stat().st_size for p in out.iterdir()) > BUDGET:
            raise RuntimeError('Byte budget')

    for speed, tolerance, frequencies in selections:
        case_id = f'grid-s{speed:03d}-t{tolerance:03d}'
        hp = Path(freeze['run_path']) / case_id / 'capture.wav'
        hc = next(c for c in freeze['cases'] if c['case_id'] == case_id)
        if sha(hp) != hardware_pins[hp]['sha256'] or sha(hp) != hc['capture_sha256']:
            raise ValueError('Hardware identity mismatch')
        nc = next(c for c in native['cases'] if (c['speed'], c['tolerance']) == (speed, tolerance))
        sp = Path(nc['retained_witness_path'])
        if sha(sp) != nc['output_pcm_sha256']:
            raise ValueError('Software identity mismatch')
        params = {p['index']:p for p in nc['parameters']}
        if params[22]['text'] != str(speed) or params[23]['text'] != str(tolerance) or params[24]['text'] != '126' or params[5]['text'] != 'ON':
            raise ValueError('Software parameter readbacks')
        hfs, raw = wavfile.read(hp)
        sfs, sw = wavfile.read(sp)
        if hfs != FS or sfs != FS or raw.dtype != np.int32 or raw.shape != (768000,4) or sw.shape != (768000,2) or sw.dtype != np.float32:
            raise ValueError('Input format mismatch')
        if not np.array_equal(sw[:,0], sw[:,1]):
            raise ValueError('Software channels differ; explicit channel policy review needed')
        hw = np.pad(raw[1719:,0].astype(np.float64) / 2**31, (0,1719))
        software = sw[:,0].astype(np.float64) / 10
        ab, split, timeline, groups = [], [], [], []
        cursor = 0
        for frequency in frequencies:
            note_start = .5 + 5 * (110,220,440).index(frequency)
            start, stop = round((note_start+1.5)*FS), round((note_start+4.0)*FS)
            pair = [hw[start:stop].copy(), software[start:stop].copy()]
            rms = [float(np.sqrt(np.mean(x*x))) for x in pair]
            gains = [.1/r for r in rms]  # provisional -20 dBFS RMS
            peak = max(float(np.max(np.abs(x*g))) for x,g in zip(pair,gains))
            headroom = min(1., .8/peak)
            gains = [g*headroom for g in gains]
            pair = [x*g for x,g in zip(pair,gains)]
            matched = [float(20*np.log10(np.sqrt(np.mean(x*x)))) for x in pair]
            if abs(matched[0]-matched[1]) > .001:
                raise ValueError('Level match failed')
            fade = np.ones(stop-start)
            fade[:240] = np.linspace(0,1,240)
            fade[-240:] = np.linspace(1,0,240)
            pair = [x*fade for x in pair]
            for label, x in [('Hardware',pair[0]),('VST3',pair[1])]*2:
                timeline.append({'start_s': cursor/FS, 'end_s':(cursor+len(x))/FS,
                                 'source': label, 'base_hz': frequency,
                                 'step_at_s': cursor/FS+.5,
                                 'vibrato_window_s':[cursor/FS+1.7,cursor/FS+2.4]})
                ab.extend([x,np.zeros(round(.35*FS))]); cursor += len(x)+round(.35*FS)
            split.extend([np.column_stack(pair),np.zeros((round(.35*FS),2))])
            metrics = next(row for row in ledger if row['hardware_case_id']==case_id and int(row['base_hz'])==frequency)
            groups.append({'base_hz':frequency,'original_frame_range':[start,stop],
                           'gain_db':{'hardware':float(20*np.log10(gains[0])), 'vst3':float(20*np.log10(gains[1]))},
                           'matched_unfaded_rms_dbfs':matched,'retained_metrics':metrics})
        filename = f's{speed:03d}-t{tolerance:03d}-hardware-vst3-ABAB.wav'
        write_audio(filename,np.concatenate(ab))
        write_audio(filename.replace('-ABAB','-split-LR'),np.concatenate(split))
        report['cases'].append({'speed':speed,'tolerance':tolerance,
                                'hardware_input':{'path':str(hp),'sha256':sha(hp)},
                                'software_input':{'path':str(sp),'sha256':sha(sp)},
                                'groups':groups,'timeline':timeline,'preview':filename})
        guide.append(f'{filename}:')
        for t in timeline:
            guide.append(f"  {t['start_s']:.2f}-{t['end_s']:.2f}s: {t['source']}, {t['base_hz']} Hz; step at {t['step_at_s']:.2f}s; vibrato {t['vibrato_window_s'][0]:.2f}-{t['vibrato_window_s'][1]:.2f}s")
        guide.append('')
    report['status']='completed'
    report['elapsed_seconds']=time.monotonic()-started
    (out/'LISTENING-GUIDE.txt').write_text('\n'.join(guide)+'\n',encoding='utf-8')
    (out/'receipt.private.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    shutil.copyfile(Path(__file__),out/'producer.py')
    print(json.dumps({'status':report['status'],'outputs':report['outputs'],
                      'bytes':sum(p.stat().st_size for p in out.iterdir())},indent=2))


if __name__ == '__main__':
    main()
