"""Render short, level-matched Setup auditions from verified source waves."""

import base64
import io
from pathlib import Path
import runpy
import wave

import numpy as np

import AudioWarhol
import Gm98NoiseFit


RATE = 24000
VARIANTS = ("standard", "light", "medium", "collapse")
SC55_EXAMPLES = {
    # (start seconds, MIDI key, duration seconds). The picked-bass figure is original.
    "sc55-piano": ("roland.sc55.native-map.msb000.pc001", ((0., 60, 1.5),)),
    "sc55-picked-bass": ("roland.sc55.native-map.msb000.pc035",
                         ((0., 40, .29), (.32, 47, .24), (.61, 43, .22), (.87, 45, .55))),
    "sc55-snare": ("roland.sc55.native-map.drums.pc001", ((0., 38, 1.5),)),
}
GM_PIANO = ("microsoft.gm98.msb000.pc001", 60)
EXAMPLES = {
    "piano": GM_PIANO,
    "gm-piano": GM_PIANO,
    "sustain": ("microsoft.gm98.msb000.pc017", 60),
    "percussion": ("microsoft.gm98.drums.pc001", 38),
    "gm-crystal": ("microsoft.gm98.msb000.pc099", 84),
    "gm-seashore": ("microsoft.gm98.msb000.pc123", 60),
    "gm-helicopter": ("microsoft.gm98.msb000.pc126", 60),
}


def gm_piano_envelope(frames):
    # Piano 1's C4 region inherits EG1 from the verified GM16.DLS instrument.
    # Attack uses the qualified GM98 loader default. See src/Gm98Volume.h.
    attack, decay, release = (RATE * 2 ** (value / (65536 * 1200))
                              for value in (-783819269, 418578432, -1114112))
    note_off = round(.7 * RATE)
    level = 1. - np.maximum(0, frames - int(np.ceil(attack))) / int(decay)
    held_level = level[note_off - 1]
    releasing = frames >= note_off
    release_frames = int(int(release) * held_level)
    level[releasing] = held_level * (1. - (frames[releasing] - note_off + 1) / release_frames)
    gain = np.where(level > 0., 10 ** (4.8 * (level - 1.)), 0.)
    return gain * np.minimum(1., (frames + 1) / attack)


def render_note(samples, rate, zone, key, *, duration=1.5, reflected=False, envelope=None):
    frames = np.arange(round(RATE * duration), dtype=np.float64)
    pitch = 2 ** ((key - zone["rootKey"] + zone["tuneCents"] / 100) / 12)
    positions = frames * (rate * pitch / RATE)
    loop = zone["loop"]
    loop_valid = loop is not None and 0 <= loop["start"] < loop["end"] <= len(samples)
    if loop_valid:
        start, end = loop["start"], loop["end"]
        if reflected and end - start > 1:
            # SC-55 reflects the sample values as well as the playback order.
            bottom = samples[start - 1] if start else 0.
            top = bottom + samples[end - 1] - samples[end - 2]
            reverse = 2 * bottom - samples[start:end - 2][::-1]
            samples = np.concatenate((samples, [top], reverse, [bottom]))
            end = len(samples)
        playing_loop = positions >= end
        positions[playing_loop] = start + (positions[playing_loop] - end) % (end - start)
    rendered = np.interp(positions, np.arange(len(samples)), samples, right=0.)
    if loop_valid:
        # Interpolate through the seam using the loop's first sample.
        seam = positions >= end - 1
        fraction = positions[seam] - (end - 1)
        rendered[seam] = (1. - fraction) * samples[end - 1] + fraction * samples[start]
    if envelope is None:
        rendered[:72] *= np.linspace(0., 1., 72)
    else:
        rendered *= envelope(frames)
    rendered[-720:] *= np.linspace(1., 0., 720)
    return rendered


def encode_audio(rendered):
    pcm = np.rint(np.clip(rendered, -1., 1.) * 32767).astype("<i2")
    output = io.BytesIO()
    with wave.open(output, "wb") as audio:
        audio.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        audio.writeframes(pcm.tobytes())
    return base64.b64encode(output.getvalue()).decode("ascii")


def gm_renders(source, seed, mode, fit, techniques, example, variants):
    project = runpy.run_path(str(Path(__file__).with_name("Project-Gm98GeneratedControls.py")))
    source_data = source.read_bytes()
    _, metadata, assets = project["project"](source_data)
    patch_id, key = EXAMPLES[example]
    patch = next(patch for patch in metadata["patches"] if patch["id"] == patch_id)
    zone = next(zone for zone in patch["zones"]
                if zone["keyLow"] <= key <= zone["keyHigh"] and zone["velocityLow"] <= 96 <= zone["velocityHigh"])
    index = next(index for index, asset in enumerate(assets) if asset["id"] == zone["asset"])
    asset = assets[index]
    rate = asset["sampleRate"]
    dls = project["child"](source_data, b"RIFF", b"DLS ")
    pool = project["child"](dls, b"LIST", b"wvpl")
    original = list(project["containers"](pool, b"wave"))[index]
    pcm = project["child"](original, b"data")
    reference = np.frombuffer(pcm, dtype="<i2").astype(np.float64) / 32768
    loop = None if asset["loop"] is None else (asset["loop"]["start"], asset["loop"]["end"])

    envelope = gm_piano_envelope if example == "gm-piano" else None
    renders = {}
    for variant in variants:
        # Recreate the same per-wave noise stream that the library worker uses.
        rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence([seed, index])))
        args = (reference, rate, loop, fit, rng, mode, True)
        if variant == "standard":
            result = Gm98NoiseFit.fit_wave(*args)
        else:
            result = AudioWarhol.fit_wave(*args, techniques=techniques, strength=variant)
        renders[variant] = render_note(result.output, rate, zone, key, envelope=envelope)
    return key, renders


def sc55_renders(projector, directory, seed, mode, fit, techniques, tone, variants):
    projector_module = runpy.run_path(str(Path(__file__).with_name("Prepare-Sc55GeneratedLibrary.py")))
    assets, patches = projector_module["project"](projector, directory)
    rate = projector_module["RATE"]
    patch_id, notes = SC55_EXAMPLES[tone]
    patch = next((patch for patch in patches if patch["id"] == patch_id), None)
    if patch is None:
        raise ValueError(f"The verified SC-55 files do not contain the {tone} preview tone.")
    by_id = {asset["id"]: (index, asset) for index, asset in enumerate(assets)}
    phrase = []
    for at, key, duration in notes:
        zones = [zone for zone in patch["zones"] if zone["keyLow"] <= key <= zone["keyHigh"]]
        if not zones:
            raise ValueError(f"The SC-55 preview tone does not contain MIDI note {key}.")
        phrase.append((at, key, duration, zones))

    renders = {}
    for variant in variants:
        phrase_audio = np.zeros(RATE * 3 // 2)
        fitted = {}
        for at, key, duration, zones in phrase:
            for zone in zones:
                index, asset = by_id[zone["asset"]]
                if index not in fitted:
                    # Use the same wave index, fit and loop seam as SC-55 library preparation.
                    rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence([seed, index])))
                    loop = asset["loop"]
                    bounds = None if loop is None or loop["end"] - loop["start"] <= 1 else (
                        loop["start"], loop["end"] - 1)
                    seams = None
                    if bounds is not None and asset["loopMode"] == 1:
                        start, end = bounds
                        seams = ((start - 1, end - 1), (start - 1, start))
                    args = (asset["reference"].astype(np.float64), rate, bounds, fit, rng, mode, True)
                    if variant == "standard":
                        result = Gm98NoiseFit.fit_wave(*args, seam_edges=seams)
                    else:
                        cuts = () if loop is None else (loop["start"], loop["end"])
                        result = AudioWarhol.fit_wave(*args, techniques=techniques, strength=variant,
                                                      split_frames=cuts, seam_edges=seams)
                    fitted[index] = result.output
                # Drum-kit notes select an instrument, and are not played as melodic transposition.
                pitch_key = asset["rootKey"] if tone == "sc55-snare" else key
                note = render_note(fitted[index], rate, zone, pitch_key, duration=duration,
                                   reflected=asset["loopMode"] == 1)
                offset = round(at * RATE)
                phrase_audio[offset:offset + len(note)] += note / len(zones)
        renders[variant] = phrase_audio
    return notes[0][1], renders


def audition(source, seed, mode, fit, techniques, example="piano", *,
             tone=None, projector=None, standard_only=False):
    variants = VARIANTS[:1] if standard_only else VARIANTS
    if tone in SC55_EXAMPLES:
        key, renders = sc55_renders(projector, source, seed, mode, fit, techniques, tone, variants)
    else:
        key, renders = gm_renders(source, seed, mode, fit, techniques, tone or example, variants)

    unit_level = {}
    for variant, data in renders.items():
        rms = float(np.sqrt(np.mean(data ** 2)))
        unit_level[variant] = data / rms if rms else data
    peak = max(float(np.max(np.abs(data))) for data in unit_level.values())
    level = min(.08, .86 / peak) if peak else .08
    return {"seed": seed, "example": tone or example, "key": key,
            "audio": {name: encode_audio(data * level) for name, data in unit_level.items()}}
