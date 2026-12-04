"""Render short, level-matched Setup auditions from one verified GM98 zone."""

import base64
import io
from pathlib import Path
import runpy
import wave

import numpy as np

import AudioWarhol
import Gm98NoiseFit


RATE = 24000
EXAMPLES = {
    "piano": ("microsoft.gm98.msb000.pc001", 60),
    "sustain": ("microsoft.gm98.msb000.pc017", 60),
    "percussion": ("microsoft.gm98.drums.pc001", 38),
}


def render_note(samples, rate, zone, key):
    frames = np.arange(RATE * 3 // 2, dtype=np.float64)
    pitch = 2 ** ((key - zone["rootKey"] + zone["tuneCents"] / 100) / 12)
    positions = frames * (rate * pitch / RATE)
    loop = zone["loop"]
    loop_valid = loop is not None and 0 <= loop["start"] < loop["end"] <= len(samples)
    if loop_valid:
        start, end = loop["start"], loop["end"]
        playing_loop = positions >= end
        positions[playing_loop] = start + (positions[playing_loop] - end) % (end - start)
    rendered = np.interp(positions, np.arange(len(samples)), samples, right=0.)
    if loop_valid:
        # Interpolate through the seam using the loop's first sample.
        seam = positions >= end - 1
        fraction = positions[seam] - (end - 1)
        rendered[seam] = (1. - fraction) * samples[end - 1] + fraction * samples[start]
    rendered[:72] *= np.linspace(0., 1., 72)
    rendered[-720:] *= np.linspace(1., 0., 720)
    return rendered


def encode_audio(rendered):
    pcm = np.rint(np.clip(rendered, -1., 1.) * 32767).astype("<i2")
    output = io.BytesIO()
    with wave.open(output, "wb") as audio:
        audio.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        audio.writeframes(pcm.tobytes())
    return base64.b64encode(output.getvalue()).decode("ascii")


def audition(source, seed, mode, fit, techniques, example="piano"):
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

    renders = {}
    for variant in ("standard", "light", "medium", "collapse"):
        # Recreate the same per-wave noise stream that the library worker uses.
        rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence([seed, index])))
        args = (reference, rate, loop, fit, rng, mode, True)
        if variant == "standard":
            result = Gm98NoiseFit.fit_wave(*args)
        else:
            result = AudioWarhol.fit_wave(*args, techniques=techniques, strength=variant)
        renders[variant] = render_note(result.output, rate, zone, key)

    unit_level = {}
    for variant, data in renders.items():
        rms = float(np.sqrt(np.mean(data ** 2)))
        unit_level[variant] = data / rms if rms else data
    peak = max(float(np.max(np.abs(data))) for data in unit_level.values())
    level = min(.08, .86 / peak) if peak else .08
    return {"seed": seed, "example": example, "key": key,
            "audio": {name: encode_audio(data * level) for name, data in unit_level.items()}}
