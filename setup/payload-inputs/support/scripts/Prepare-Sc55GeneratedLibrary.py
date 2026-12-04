"""Prepare private SC-55 v1.21 wave files and the exact QnD key/partial map."""

import argparse
import hashlib
import io
import json
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import tempfile
import time

import numpy as np

import Gm98NoiseFit as fit
import AudioWarholPreparation as warhol


HERE = Path(__file__).resolve().parent
GM_FILES = runpy.run_path(str(HERE / "Prepare-Gm98GeneratedLibrary.py"))
RATE = 32000
OUTPUT_BUDGET = 64 * 1024 * 1024
PROVENANCE_BUDGET = 160 * 1024 * 1024
SECONDS_BUDGET = 180


def sha(data):
    return hashlib.sha256(data).hexdigest()


def project(probe, directory):
    result = subprocess.run([str(probe.resolve()), str(directory.resolve())],
                            capture_output=True, timeout=80, check=True)
    if len(result.stdout) > OUTPUT_BUDGET:
        raise ValueError("SC-55 reference stream exceeded its budget")
    stream = io.BytesIO(result.stdout)

    def take(size):
        data = stream.read(size)
        if len(data) != size:
            raise ValueError("Truncated SC-55 reference stream")
        return data

    def read_words(count=1):
        return struct.unpack("<" + "I" * count, take(count * 4))

    if take(8) != b"QNSC5501":
        raise ValueError("Unrecognized SC-55 projection stream")
    count, = read_words()
    if not 1 <= count <= 2048:
        raise ValueError("Invalid SC-55 sample count")
    assets = []
    for index in range(count):
        frames, mode, span, key, pitch_init, pitch_sustain = read_words(6)
        if not (1 <= frames <= 65536 and span < frames and mode <= 2 and key <= 127):
            raise ValueError("Invalid SC-55 source geometry")
        raw = take(4 * frames)
        loop = None if mode == 2 else {"start": frames - span - 1, "end": frames}
        assets.append({
            "id": f"sc55-wave-{index:04}", "frames": frames, "rootKey": key,
            "loop": loop, "loopMode": mode, "pitchInitWord": pitch_init,
            "pitchSustainWord": pitch_sustain, "referencePcmSha256": sha(raw),
            "reference": np.frombuffer(raw, dtype="<f4"),
        })

    count, = read_words()
    if not 1 <= count <= 1000:
        raise ValueError("Invalid SC-55 patch count")
    patches = {}
    for _ in range(count):
        size, = read_words()
        if not 1 <= size <= 96:
            raise ValueError("Invalid SC-55 patch identifier size")
        patch_id = take(size).decode("ascii")
        if not patch_id.startswith("roland.sc55.") or patch_id in patches:
            raise ValueError("Duplicate or incompatible SC-55 patch identifier")
        zone_count, = read_words()
        if not 1 <= zone_count <= 256:
            raise ValueError("Invalid SC-55 patch zone count")
        zones = []
        ends = [-1, -1]
        for _ in range(zone_count):
            low, high, partial, instrument, index = read_words(5)
            if not (low <= high <= 127 and partial < 2 and low > ends[partial] and index < len(assets)):
                raise ValueError("Invalid SC-55 patch route")
            ends[partial] = high
            asset = assets[index]
            zones.append({
                "asset": asset["id"], "keyLow": low, "keyHigh": high,
                "velocityLow": 1, "velocityHigh": 127, "rootKey": asset["rootKey"], "tuneCents": 0,
                "loop": asset["loop"], "partial": partial, "instrument": instrument,
            })
        patches[patch_id] = {"id": patch_id, "zones": zones}
    if stream.read(1):
        raise ValueError("Unexpected trailing SC-55 projection data")
    return assets, list(patches.values())


def prepare(args):
    recipe = warhol.recipe_from_args(args)
    probe = args.projection.resolve(strict=True)
    assets, patches = project(probe, args.source)
    roster = json.loads((HERE.parent / "config/owner-media-inputs-v1.json").read_bytes())
    inputs = {entry["filename"]: entry["sha256"] for entry in roster["files"]
              if entry["placement"].startswith("SC-55/v1.21/")}
    if roster["schema"] != 1 or len(inputs) != 5:
        raise ValueError("Missing pinned SC-55 source identities")
    settings = {
        "family": "sc55-v1.21", "mode": args.mode, "fit": args.fit,
        "seed": args.seed, "phasePass": not args.skip_phase, "workingRateFactor": fit.FACTOR,
        "retainWorkingPcm": args.provenance_dir is not None,
        "numpy": np.__version__, "sourceSha256": inputs,
        "tools": {part.name: warhol.tool_digest(part, recipe) for part in (Path(__file__), Path(fit.__file__), probe)},
    }
    if recipe is not None:
        settings["audioWarhol"] = recipe
    if args.audit_only:
        return {"settings": settings, "waves": len(assets), "patches": len(patches),
                "regions": sum(len(patch["zones"]) for patch in patches),
                "loopModes": {str(mode): sum(asset["loopMode"] == mode for asset in assets) for mode in range(3)}}

    destination = args.destination.resolve()
    provenance = args.provenance_dir.resolve() if args.provenance_dir is not None else None
    if destination.exists():
        raise ValueError("Choose a new SC-55 cache folder")
    if provenance is not None and (provenance.exists() or provenance.is_relative_to(destination)
                                   or destination.is_relative_to(provenance)):
        raise ValueError("Choose a fresh provenance directory outside the SC-55 cache")
    frames = sum(asset["frames"] for asset in assets)
    estimate = frames * 4 + 44 * len(assets) + 4 * 1024 * 1024
    if estimate > OUTPUT_BUDGET:
        raise ValueError("The SC-55 generated library would exceed its output budget")
    destination.parent.mkdir(parents=True, exist_ok=True)
    if provenance is not None:
        if frames * fit.FACTOR * 8 + 256 * len(assets) > PROVENANCE_BUDGET:
            raise ValueError("SC-55 provenance would exceed its output budget")
        provenance.parent.mkdir(parents=True, exist_ok=True)
        if shutil.disk_usage(provenance.parent).free < args.minimum_free_bytes + PROVENANCE_BUDGET:
            raise OSError("Insufficient free space for SC-55 provenance")
    budget = OUTPUT_BUDGET + (PROVENANCE_BUDGET if provenance is not None else 0)
    if shutil.disk_usage(destination.parent).free < args.minimum_free_bytes + budget:
        raise OSError("Insufficient free space for the SC-55 library")
    stage = Path(tempfile.mkdtemp(prefix=destination.name + ".incoming-", dir=destination.parent))
    (stage / "audio").mkdir()
    started = time.monotonic()
    ledger, waves = [], []
    working = None
    try:
        if provenance is not None:
            working = Path(tempfile.mkdtemp(prefix=provenance.name + ".incoming-", dir=provenance.parent))
        for index, asset in enumerate(assets):
            if time.monotonic() - started > SECONDS_BUDGET:
                raise RuntimeError("SC-55 preparation exceeded its runtime budget")
            reference = asset.pop("reference").astype(np.float64)
            loop = asset["loop"]
            bounds = (loop["start"], loop["end"] - 1) if loop and loop["end"] - loop["start"] > 1 else None
            # EmuSC's reflected loop turns at the frame before its start
            # and at the penultimate forward frame.
            seams = None
            if bounds is not None and asset["loopMode"] == 1:
                start, end = bounds
                seams = ((start - 1, end - 1), (start - 1, start))
            rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence([args.seed, index])))
            try:
                cuts = (loop["start"], loop["end"]) if loop is not None else ()
                solve = warhol.fitter(fit.fit_wave, recipe, split_frames=cuts)
                result = solve(reference, RATE, bounds, args.fit, rng, args.mode, not args.skip_phase,
                               seam_edges=seams)
            except RuntimeError as error:
                raise RuntimeError(f'{asset["id"]}: {error}') from error
            path = "audio/" + asset["id"] + ".wav"
            encoded = GM_FILES["float_wave"](result.output, RATE)
            (stage / path).write_bytes(encoded)
            ledger.append({"id": asset["id"], "path": path, "sha256": sha(encoded)})
            record = {**asset, **result.metrics}
            if recipe is not None:
                record.update(warhol.wave_receipt(result.output, encoded))
            if working is not None:
                retained = working / (asset["id"] + ".npy")
                np.save(retained, result.generated.astype("<f8"), allow_pickle=False)
                record["workingPcm"] = {"file": retained.name, "sha256": sha(retained.read_bytes()),
                                        "sampleRate": RATE * fit.FACTOR}
            waves.append(record)

        metadata = GM_FILES["json_bytes"]({"schema": 1, "patches": patches, "sc55Waves": [
            {name: wave[name] for name in ("id", "frames", "loop", "loopMode", "pitchInitWord", "pitchSustainWord")}
            for wave in waves
        ]})
        (stage / "patch-metadata.json").write_bytes(metadata)
        ledger_bytes = GM_FILES["json_bytes"]({"schema": 1, "patchesSha256": sha(metadata), "assets": ledger})
        (stage / "sample-ledger.json").write_bytes(ledger_bytes)
        summary = {
            "waves": len(waves), "patches": len(patches), "minimumFit": min(wave["fit"] for wave in waves),
            "aboveUnityWaves": sum(wave["clipSamples"] > 0 for wave in waves),
            "maximumRmsDifference": max(abs(wave.get("exportRms", 0) - wave.get("referenceRms", 0)) for wave in waves),
            "ledgerSha256": sha(ledger_bytes),
        }
        (stage / "preparation-receipt.json").write_bytes(GM_FILES["json_bytes"]({
            "settings": settings, "summary": summary, "waves": waves,
        }))
        if working is not None:
            working.rename(provenance)
        stage.rename(destination)
        return summary
    except Exception as error:
        (stage / "preparation-failure.json").write_bytes(
            GM_FILES["json_bytes"]({"settings": settings, "error": str(error)}))
        raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("projection", type=Path, help="Built QndSc55CacheProjection executable")
    parser.add_argument("source", type=Path, help="Exact SC-55 v1.21 owner ROM folder")
    parser.add_argument("destination", type=Path, nargs="?")
    parser.add_argument("--audit-only", action="store_true")
    parser.add_argument("--mode", choices=("residual", "approximation"), default="residual")
    parser.add_argument("--fit", type=float, default=.999)
    parser.add_argument("--seed", type=int, default=917)
    parser.add_argument("--skip-phase", action="store_true")
    parser.add_argument("--provenance-dir", type=Path)
    parser.add_argument("--minimum-free-bytes", type=int, default=0)
    warhol.add_arguments(parser)
    args = parser.parse_args()
    if (not args.audit_only and args.destination is None) or not (
        0 < args.fit < 1 and 0 <= args.seed < 2**64 and args.minimum_free_bytes >= 0
    ):
        parser.error("Expected an output folder, a fit in (0, 1), a uint64 seed and a nonnegative storage floor")
    try:
        print(json.dumps(prepare(args), indent=2))
    except subprocess.CalledProcessError as error:
        message = error.stderr.decode("utf-8", "replace").strip()
        parser.exit(1, f"SC-55 projection failed ({error.returncode}): {message}\n")
