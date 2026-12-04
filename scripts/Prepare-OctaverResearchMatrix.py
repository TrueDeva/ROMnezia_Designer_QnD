"""Write the finite research design only. No device, audio or emulator access."""
import argparse
import hashlib
import json
from collections import Counter
from pathlib import Path


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args()
    def config(pitch=0,formant=0,correction=True,mix=126,fx_rec=True):
        return dict(pitch_cents=pitch,formant_display=formant,formant_wire=formant+64,
            correction_on=correction,speed=0,tolerance=0,mix_wire=mix,fx_rec=fx_rec)
    profiles={'Menace':config(-1200,0),'Scream':config(1200,0),
        'Destroy':config(1200,62),'Beyond Recognition':config(-1200,62)}
    configs={'Dry':config(correction=False,fx_rec=False),'Inserted Mix 0':config(correction=False,mix=0),
        'Neutral on':config(),'Neutral off':config(correction=False),**profiles,
        'Menace correction off':config(-1200,0,False),'Scream correction off':config(1200,0,False)}
    cases=[]
    def add(block,signal,seconds,setting,**extra):
        state=configs[setting] if isinstance(setting,str) else setting
        assert state['speed']==state['tolerance']==0
        assert -1200<=state['pitch_cents']<=1200 and -62<=state['formant_display']<=62
        cases.append(dict(case_id=f'{block}-{sum(c["block"]==block for c in cases)+1:03d}',block=block,
            signal=signal,seconds=seconds,sample_rate=48000,setting_name=setting if isinstance(setting,str) else 'Diagnostic',
            controls=state,history='declared_two_second_silence_not_cold_reset',role='discrimination') | extra)
    for name in ['Dry','Inserted Mix 0','Neutral on','Neutral off',*profiles]:
        add('B01','calibration-nonperiodic-marker-and-pitched-step',12,name)
    mechanism_signals=['sine-ladder','pitch-synchronous-tagged-pulse-trains','vowel-harmonic-ladder',
        'isolated-clicks-and-voiced-embedded-clicks','log-chirp','inharmonic-dyad',
        'seeded-white-pink-noise','voiced-unvoiced-switches']
    for signal in mechanism_signals:
        for name in ['Neutral on','Neutral off',*profiles,'Menace correction off','Scream correction off']:
            add('B02',signal,12,name)
    for pitch in [-1200,0,1200]:
        for formant in [-62,-31,-15,0,15,31,62]:
            for correction in [False,True]:
                add('B03','synthetic-vowels-3-f0-by-3-envelopes',20,config(pitch,formant,correction))
    for pitch in [-1200,-700,-100,-1,0,1,100,700,1200]:
        for formant in [0,62]:
            add('B04','six-register-pitch-ratio-pack',14,config(pitch,formant,False))
    for pitch in [-1200,0,1200]:
        for formant in [0,62]:
            add('B04','six-register-pitch-ratio-pack',14,config(pitch,formant,True))
    input_notes=[24,28,33,36,40,45,50,55,60,65,69,74,79,84,89,96]
    for bank in [0,1]:
        for wave in ['sine','bandlimited-saw','missing-fundamental']:
            for name in profiles:
                add('B05',f'register-bank-{bank+1}-{wave}',26,name,
                    midi_notes=input_notes[bank*8:(bank+1)*8])
    for signal in ['detune-midpoint-and-signed-steps','vibrato-and-glide','dropouts-and-reacquisition','live-pitch-formant-steps']:
        for name in profiles:
            add('B06',signal,20,name,requires_qualified_parameter_events=signal=='live-pitch-formant-steps')
    for prelude in ['preceding-low-note','preceding-high-note']:
        for name in profiles:
            add('B06','same-target-after-history-prelude',20,name,conditioning=prelude)
    for level in [-60,-48,-36,-24]:
        for signal in ['harmonic-level-probe','vowel-with-seeded-noise']:
            for name in profiles:
                add('B07',signal,16,name,source_peak_dbfs=level)
    for signal in ['harmonic-level-probe','vowel-with-seeded-noise']:
        for name in profiles:
            add('B07',signal,16,name,source_peak_dbfs=-36,polarity=-1)
    clips=['training-vocal-sustain','training-spoken-consonants','training-bass','training-flute',
        'heldout-vocal-phrase','heldout-pluck','heldout-pad','heldout-dyad']
    for clip in clips:
        for name in ['Dry',*profiles]:
            add('B08',clip,12,name,role='heldout' if clip.startswith('heldout') else 'development',
                requires_owner_source_identity=True)
    anchors=[('Menace',110),('Scream',440),('Destroy',220),('Beyond Recognition',110),('Scream',1760),('Menace',55)]
    for name,hz in anchors:
        for mode in ['unobserved-a','readonly-debug','unobserved-b','different-note-prehistory']:
            add('B09','repeat-history-anchor',16,name,base_hz=hz,observation_mode=mode,
                requires_debug_qualification=mode=='readonly-debug')
    for signal in ['rate-check-sine','rate-check-vowel']:
        for name in profiles:
            add('B10',signal,16,name,conditional=True,requires_qualified_44100_route=True)
            cases[-1]['sample_rate']=44100
    expected={'B01':8,'B02':64,'B03':42,'B04':24,'B05':24,'B06':24,'B07':40,'B08':40,'B09':24,'B10':8}
    assert dict(Counter(c['block'] for c in cases))==expected
    seconds=sum(c['seconds'] for c in cases)
    assert len(cases)==298 and seconds==4776
    # Each live batch is separately admitted. Do not launch this manifest directly.
    batches=[]
    for block in expected:
        group=[c for c in cases if c['block']==block]
        for i in range(0,len(group),18):
            subset=group[i:i+18]
            payload=sum(c['seconds']*c['sample_rate']*4*4 for c in subset)
            assert payload<360_000_000
            batches.append(dict(batch_id=f'{block}-batch-{i//18+1}',cases=[c['case_id'] for c in subset],
                maximum_pcm_bytes=payload,maximum_files=250,maximum_retained_bytes=450_000_000,
                maximum_wall_seconds=1200,free_floor_bytes=600_000_000_000,
                required_free_before_batch_bytes=600_500_000_000,owner='QnD Octaver',
                retention='Hardware evidence: lossless local compression and 30-day owner review'))
    result=dict(schema='romnezia.octaver-research-matrix.v1',date='2026-11-01',ticket='RMNZ-884',
        status='planned_not_executable',generator_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        target='UR22C hardware Octaver',profiles=profiles,configs=configs,block_counts=expected,
        maximum_audio_cases=len(cases),maximum_signal_seconds=seconds,
        maximum_pcm_bytes=sum(c['seconds']*c['sample_rate']*4*4 for c in cases),
        fixed_controls=dict(input=1,slot=1,correction_key='C',scale='Chromatic',midi_control='Off',
            enabled_notes='all twelve',note_limits=['C-2','G8'],monitor_mutes='both buses; read-only gate'),
        execution_policy=['Design ceiling, not an instruction to run every case',
            'Reuse compatible verified captures; all four named profiles remain fixed at Speed/Tolerance 0',
            'B02 ranks mechanisms before admitting the broad B03/B04/B05 blocks',
            'Use state-reviewed seeded within-block randomization and interleaved anchors; preserve history comparisons as ordered groups',
            'Holdout files are excluded from fitting; unavailable owner clips stay pending',
            'B10 is conditional: no rate/driver changes are executed by this plan',
            'No new hardware/memory/firmware operations were performed by the generator'],
        existing_evidence=dict(root='octaver-matrix-20261101-v3',
            verified_flute_cases=5,harmonic_dry='retained; source gate reconciles at separately established lag 649',
            restoration='Unresolved final state; requires a fresh bounded repair and post-disconnect verification before any new acquisition'),
        emulator_plan=dict(maximum_cases=324,definition='9 pitch values x 9 formant values x Correction off/on x 2 declared initial states',
            pitch_values=[-1200,-1199,-700,-1,0,1,700,1199,1200],
            formant_display_values=[-62,-61,-31,-1,0,1,31,61,62],
            maximum_wall_seconds=3600,maximum_retained_bytes=32_000_000,
            qualification='Original ARM control execution only; separate audio DSP ISA/execution not recovered'),
        memory_plan=dict(mode='existing qualified read-only scalar/ring methods',instrumented_audio_cases=6,
            source_block='B09',maximum_words_per_scalar_batch=8,maximum_retained_trace_bytes=16_000_000,
            qualification='Sequential reads are not atomic; native packet ordinals differ from USB/audio/QPC clocks',
            no_new_ram_patch=True),batches=batches,cases=cases)
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({k:result[k] for k in ['maximum_audio_cases','maximum_signal_seconds','maximum_pcm_bytes','block_counts']}))


if __name__=='__main__':main()
