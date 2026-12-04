"""Prepare a private GM98 generated library and optionally register it for QnD."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import struct
import tempfile
import time

import numpy as np

import Gm98NoiseFit as fit
import AudioWarholPreparation as warhol


HERE = Path(__file__).resolve().parent
PROJECTOR = HERE / "Project-Gm98GeneratedControls.py"
BYTE_BUDGET = 100 * 1024 * 1024
SECONDS_BUDGET = 180


def digest(data):
    return hashlib.sha256(data).hexdigest()


def json_bytes(value):
    return (json.dumps(value, indent=2, allow_nan=False) + "\n").encode("utf-8")


def float_wave(samples, rate):
    fmt = struct.pack("<HHIIHH", 3, 1, rate, rate * 4, 4, 32)
    pcm = samples.tobytes()
    riff = b"WAVEfmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(pcm)) + pcm
    return b"RIFF" + struct.pack("<I", len(riff)) + riff


def verify(root, settings, provenance=None):
    report = json.loads((root / "preparation-receipt.json").read_bytes())
    ledger = json.loads((root / "sample-ledger.json").read_bytes())
    if (report["settings"] != settings or len(ledger["assets"]) != 495
            or digest((root / "patch-metadata.json").read_bytes()) != ledger["patchesSha256"]
            or digest((root / "gm98-controls.dls").read_bytes()) != ledger["gm98ControlsSha256"]):
        raise ValueError("Existing cache identity is different or incomplete")
    for asset in ledger["assets"]:
        if digest((root / asset["path"]).read_bytes()) != asset["sha256"]:
            raise ValueError("A prepared WAV does not match the ledger")
    if provenance is not None:
        for wave in report["waves"]:
            retained = wave["workingPcm"]
            if digest((provenance / retained["file"]).read_bytes()) != retained["sha256"]:
                raise ValueError("A retained generated waveform does not match its receipt")
    return report["summary"]


def prepare(source, destination, settings, provenance, free_floor):
    if destination.exists():
        return verify(destination, settings, provenance)
    if provenance is not None and (provenance.exists() or provenance.is_relative_to(destination)
                                   or destination.is_relative_to(provenance)):
        raise ValueError("Choose a fresh provenance directory outside the playback cache")

    project = runpy.run_path(str(PROJECTOR))
    controls, patches, layout = project["project"](source)
    dls = project["child"](source, b"RIFF", b"DLS ")
    pool = project["child"](dls, b"LIST", b"wvpl")
    source_waves = list(project["containers"](pool, b"wave"))
    estimated = sum(asset["frames"] for asset in layout) * (36 if provenance is not None else 4)
    if estimated + 2 * 1024 * 1024 > BYTE_BUDGET:
        raise ValueError("The requested output exceeds the preparation budget")

    destination.parent.mkdir(parents=True, exist_ok=True)
    parents = {destination.parent}
    if provenance is not None:
        provenance.parent.mkdir(parents=True, exist_ok=True)
        parents.add(provenance.parent)
    if any(shutil.disk_usage(parent).free < free_floor + BYTE_BUDGET for parent in parents):
        raise OSError("Insufficient free space for the requested preparation")
    stage = Path(tempfile.mkdtemp(prefix=destination.name + ".incoming-", dir=destination.parent))
    started = time.monotonic()
    recipe = settings.get("audioWarhol")
    solve = warhol.fitter(fit.fit_wave, recipe)
    working = None
    try:
        if provenance is not None:
            working = Path(tempfile.mkdtemp(prefix=provenance.name + ".incoming-", dir=provenance.parent))
        (stage / "audio").mkdir()
        waves, assets = [], []
        for index, (original, asset) in enumerate(zip(source_waves, layout, strict=True)):
            if time.monotonic() - started > SECONDS_BUDGET:
                raise RuntimeError("Preparation exceeded its runtime budget")
            pcm = project["child"](original, b"data")
            reference = np.frombuffer(pcm, dtype="<i2").astype(np.float64) / 32768
            loop = asset["loop"]
            bounds = (loop["start"], loop["end"]) if loop is not None else None
            rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence([settings["seed"], index])))
            try:
                result = solve(reference, asset["sampleRate"], bounds, settings["fit"],
                               rng, settings["mode"], settings["phasePass"])
            except RuntimeError as error:
                raise RuntimeError(f'{asset["id"]}: {error}') from error
            name = asset["id"] + ".wav"
            path = "audio/" + name
            encoded = float_wave(result.output, asset["sampleRate"])
            (stage / path).write_bytes(encoded)
            assets.append({"id": asset["id"], "path": path, "sha256": digest(encoded)})
            record = {"asset": asset["id"], "frames": asset["frames"],
                      "sampleRate": asset["sampleRate"], "referencePcmSha256": digest(pcm), **result.metrics}
            if recipe is not None:
                record.update(warhol.wave_receipt(result.output, encoded))
            if working is not None:
                retained = working / (asset["id"] + ".npy")
                np.save(retained, result.generated.astype("<f8"), allow_pickle=False)
                record["workingPcm"] = {"file": retained.name, "sha256": digest(retained.read_bytes()),
                                        "sampleRate": asset["sampleRate"] * fit.FACTOR}
            waves.append(record)

        patch_bytes = json_bytes(patches)
        (stage / "patch-metadata.json").write_bytes(patch_bytes)
        (stage / "gm98-controls.dls").write_bytes(controls)
        (stage / "sample-ledger.json").write_bytes(json_bytes({
            "schema": 1, "patchesSha256": digest(patch_bytes),
            "gm98ControlsSha256": digest(controls), "assets": assets,
        }))
        summary = {
            "waves": len(waves), "patches": len(patches["patches"]),
            "minimumFit": min(wave["fit"] for wave in waves),
            "phaseReflections": sum(wave.get("reflected", False) for wave in waves),
            "aboveUnityWaves": sum(wave["clipSamples"] > 0 for wave in waves),
            "aboveUnitySamples": sum(wave["clipSamples"] for wave in waves),
            "nearNullWaves": sum(wave.get("nearNull", False) for wave in waves),
            "maximumRmsDifference": max(abs(wave.get("exportRms", 0) - wave.get("referenceRms", 0)) for wave in waves),
            "maximumExportGuardJump": max(wave.get("exportGuardJump", 0) for wave in waves),
            "maximumFitSteps": max(wave["steps"] for wave in waves),
        }
        (stage / "preparation-receipt.json").write_bytes(json_bytes({
            "settings": settings, "summary": summary, "waves": waves,
        }))
        verify(stage, settings, working)
        if working is not None:
            working.rename(provenance)
        stage.rename(destination)
        return summary
    except Exception as error:
        (stage / "preparation-failure.json").write_bytes(json_bytes({"settings": settings, "error": str(error)}))
        raise


def register(path, destination):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".generated-root-", delete=False) as stream:
        stream.write((str(destination) + "\n").encode("utf-8"))
        temporary = Path(stream.name)
    os.replace(temporary, path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Pinned owner GM16.DLS")
    parser.add_argument("destination", type=Path)
    parser.add_argument("--mode", choices=("approximation", "residual"), default="residual")
    parser.add_argument("--fit", type=float, default=.999)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--skip-phase", action="store_true")
    parser.add_argument("--provenance-dir", type=Path)
    parser.add_argument("--registration", type=Path, help="Write a QnD generated-media-root.txt selection after validation")
    parser.add_argument("--minimum-free-bytes", type=int, default=0)
    warhol.add_arguments(parser)
    args = parser.parse_args()
    try:
        recipe = warhol.recipe_from_args(args)
    except ValueError as error:
        parser.error(str(error))
    if not 0 < args.fit < 1 or not 0 <= args.seed < 2**64 or args.minimum_free_bytes < 0:
        parser.error("Expected a fit strictly between zero and one, a uint64 seed and nonnegative storage floor")
    source = args.source.read_bytes()
    destination = args.destination.resolve()
    provenance = args.provenance_dir.resolve() if args.provenance_dir is not None else None
    if args.registration is not None:
        registration = args.registration.resolve()
        if (registration.name != "generated-media-root.txt" or registration.is_relative_to(destination)
                or (provenance is not None and registration.is_relative_to(provenance))):
            parser.error("Expected generated-media-root.txt outside the library and provenance folders")
    settings = {
        "sourceSha256": digest(source), "mode": args.mode, "fit": args.fit, "seed": args.seed,
        "phasePass": not args.skip_phase, "retainWorkingPcm": provenance is not None,
        "workingRateFactor": fit.FACTOR, "numpy": np.__version__,
        "toolSha256": {part.name: warhol.tool_digest(part, recipe)
                       for part in (Path(__file__), Path(fit.__file__), PROJECTOR)},
    }
    if recipe is not None:
        settings["audioWarhol"] = recipe
        settings["toolSha256"]["AudioWarhol.py"] = warhol.tool_digest(HERE / "AudioWarhol.py", recipe)
    summary = prepare(source, destination, settings, provenance, args.minimum_free_bytes)
    if args.registration is not None:
        register(registration, destination)
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
