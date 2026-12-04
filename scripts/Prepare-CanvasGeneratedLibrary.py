"""Prepare the six authored Canvas patches in a private generated sample cache."""

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
from hashlib import file_digest
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import time

import numpy as np

import CanvasNoiseFit as fit
import Gm98NoiseFit as core
import AudioWarholPreparation as warhol


HERE = Path(__file__).resolve().parent
GM_PREPARER = HERE / "Prepare-Gm98GeneratedLibrary.py"
GM_FILES = runpy.run_path(str(GM_PREPARER))
METADATA = HERE.parent / "config/canvas-factory-v1.json"
OWNER_ROSTER = HERE.parent / "config/owner-media-inputs-v1.json"
OWNER_PLACEMENTS = (
    "SC-88/v1.00/control.bin", "SC-88/v1.00/wave.bin",
    "Sound-Canvas-VA/v1.1.6-reference/SCCore.dll",
)
FIT_CHOICES = ("0.9", "0.99", "0.999", "0.999999999")
PATCH_COUNT = 6
CONTROL_BUDGET = 4 * 1024 * 1024
DIAGNOSTIC_BUDGET = 16 * 1024
OUTPUT_BUDGET = 16 * 1024 * 1024
PROVENANCE_BUDGET = 52 * 1024 * 1024
PROJECTION_SECONDS = 30
FIT_SECONDS = 150


def digest_file(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def owner_inputs(source, explicit=(None, None, None)):
    roster = json.loads(OWNER_ROSTER.read_bytes())
    entries = {entry["placement"]: entry for entry in roster["files"]
               if entry["placement"] in OWNER_PLACEMENTS}
    if roster["schema"] != 1 or set(entries) != set(OWNER_PLACEMENTS):
        raise ValueError("Missing exact Canvas source identities")
    if any(path is not None for path in explicit):
        if any(path is None for path in explicit):
            raise ValueError("Provide all three explicit Canvas input paths")
        staged = {placement: path.resolve(strict=True)
                  for placement, path in zip(OWNER_PLACEMENTS, explicit, strict=True)}
    else:
        staged = {placement: source / entries[placement]["filename"] for placement in OWNER_PLACEMENTS}
        # Recognize an existing exact owner-media tree without making copies.
        if not any(os.path.lexists(path) for path in staged.values()):
            staged = {placement: source / placement for placement in OWNER_PLACEMENTS}
    ordered, hashes = [], {}
    for placement, path in staged.items():
        entry = entries[placement]
        if path.stat().st_size != entry["bytes"] or digest_file(path) != entry["sha256"]:
            raise ValueError(f"Canvas source identity differs: {entry['filename']}")
        ordered.append(str(path))
        hashes[entry["filename"]] = entry["sha256"]
    return ordered, hashes


def run_projection(command, limit):
    deadline = time.monotonic() + PROJECTION_SECONDS
    with subprocess.Popen(
        command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    ) as child, ThreadPoolExecutor(max_workers=2) as readers:
        budgets = (limit, DIAGNOSTIC_BUDGET)
        tasks = {readers.submit(stream.read, size + 1): index
                 for index, (stream, size) in enumerate(zip((child.stdout, child.stderr), budgets, strict=True))}
        results = [b"", b""]
        try:
            for task in as_completed(tasks, timeout=PROJECTION_SECONDS):
                index = tasks[task]
                data = task.result()
                if len(data) > budgets[index]:
                    raise ValueError("Canvas native projection exceeded its byte budget")
                results[index] = data
            code = child.wait(timeout=max(.01, deadline - time.monotonic()))
        except (TimeoutError, subprocess.TimeoutExpired) as error:
            raise TimeoutError("Canvas native projection timed out") from error
        finally:
            if child.poll() is None:
                child.kill()
    if code:
        raise subprocess.CalledProcessError(code, command, stderr=results[1])
    return results[0]


def overlaps(left, right):
    return left.is_relative_to(right) or right.is_relative_to(left)


def output_paths(args, owner_locations):
    destination = args.destination.resolve()
    provenance = args.provenance_dir.resolve() if args.provenance_dir is not None else None
    if os.path.lexists(args.destination) or any(overlaps(destination, owner) for owner in owner_locations):
        raise ValueError("Choose a new Canvas cache folder outside the owner inputs")
    if provenance is not None and (os.path.lexists(args.provenance_dir) or overlaps(provenance, destination)
                                   or any(overlaps(provenance, owner) for owner in owner_locations)):
        raise ValueError("Choose a fresh provenance folder outside the cache and owner inputs")
    destination.parent.mkdir(parents=True, exist_ok=True)
    budget = OUTPUT_BUDGET
    if provenance is not None:
        provenance.parent.mkdir(parents=True, exist_ok=True)
        if provenance.parent.stat().st_dev == destination.parent.stat().st_dev:
            budget += PROVENANCE_BUDGET
        if shutil.disk_usage(provenance.parent).free < args.minimum_free_bytes + PROVENANCE_BUDGET:
            raise OSError("Insufficient free space for Canvas provenance")
    if shutil.disk_usage(destination.parent).free < args.minimum_free_bytes + budget:
        raise OSError("Insufficient free space for the Canvas library")
    return destination, provenance


def publish(stage, destination, working, provenance):
    if os.path.lexists(destination) or (provenance is not None and os.path.lexists(provenance)):
        raise FileExistsError("A Canvas output folder appeared during preparation")
    if working is not None:
        working.rename(provenance)
    try:
        stage.rename(destination)
    except OSError:
        if working is not None:
            provenance.rename(working)
        raise


def reference_record(geometry, samples):
    return {
        "id": geometry.asset_id, "frames": geometry.frames, "loopStart": geometry.loop_start,
        "playbackMode": geometry.mode, "referenceFloat32Sha256": fit.sha256(samples.tobytes()),
    }


def fit_assets(stage, working, geometries, references, args, started, recipe=None):
    assets, waves = [], []
    for index, (geometry, reference) in enumerate(zip(geometries, references, strict=True)):
        if time.monotonic() - started > FIT_SECONDS:
            raise RuntimeError("Canvas preparation exceeded its runtime budget")
        try:
            fitted = fit.fit_wave(geometry, reference, args.mode, fit=float(args.fit), seed=args.seed,
                                  asset_index=index, check_phase=not args.skip_phase, audio_warhol=recipe)
        except (ValueError, RuntimeError) as error:
            raise RuntimeError(f"{geometry.asset_id}: {error}") from error
        if (fitted.output.shape != (geometry.frames,) or fitted.output.dtype != np.dtype("<f4")
                or not np.isfinite(fitted.output).all()):
            raise RuntimeError(f"Invalid generated Canvas output: {geometry.asset_id}")
        route = f"audio/{geometry.asset_id}.wav"
        encoded = GM_FILES["float_wave"](fitted.output, fit.POINT_RATE)
        (stage / route).write_bytes(encoded)
        asset = {"id": geometry.asset_id, "path": route, "sha256": fit.sha256(encoded)}
        record = {**reference_record(geometry, reference), **fitted.metrics}
        if recipe is not None:
            record.update(warhol.wave_receipt(fitted.output, encoded))
        if working is not None:
            path = working / f"{geometry.asset_id}.npy"
            np.save(path, fitted.generated.astype("<f8", copy=False), allow_pickle=False)
            record["workingPcm"] = {"file": path.name, "sha256": digest_file(path),
                                    "sampleRate": fit.POINT_RATE * core.FACTOR}
        assets.append(asset)
        waves.append(record)
    return assets, waves


def prepare(args):
    recipe = warhol.recipe_from_args(args)
    probe = args.projection.resolve(strict=True)
    source = args.source.resolve(strict=True)
    explicit = (args.control, args.wave, args.studio)
    owner_paths, owner_hashes = owner_inputs(source, explicit)
    if not args.audit_only:
        owner_locations = tuple(map(Path, owner_paths)) if args.control is not None else (source,)
        destination, provenance = output_paths(args, owner_locations)
    metadata = METADATA.read_bytes()
    geometries = fit.read_metadata(metadata)
    projector_hash = digest_file(probe)
    source_data = run_projection([str(probe), "--stream-owner-waves", *owner_paths],
                                 fit.source_wire_bytes(geometries))
    controls = run_projection([str(probe), "--canvas-control", *owner_paths], CONTROL_BUDGET)
    if not controls:
        raise ValueError("Canvas native projection returned empty controls")
    if owner_inputs(source, explicit) != (owner_paths, owner_hashes) or digest_file(probe) != projector_hash:
        raise ValueError("Canvas projection inputs changed during preparation")
    references = fit.read_source_wire(source_data, geometries)
    settings = {
        "family": "canvas-factory-v1", "mode": args.mode, "fit": float(args.fit), "seed": args.seed,
        "phasePass": not args.skip_phase, "retainWorkingPcm": args.provenance_dir is not None,
        "workingRateFactor": core.FACTOR, "numpy": np.__version__, "sourceSha256": owner_hashes,
        "sourceWireSha256": fit.sha256(source_data), "patchesSha256": fit.sha256(metadata),
        "canvasControlsSha256": fit.sha256(controls),
        "tools": {**{part.name: warhol.tool_digest(part, recipe)
                     for part in (Path(__file__), Path(fit.__file__), Path(core.__file__), GM_PREPARER)},
                  probe.name: projector_hash},
    }
    if recipe is not None:
        settings["audioWarhol"] = recipe
    if args.audit_only:
        return {"settings": settings, "patches": PATCH_COUNT,
                "waves": [reference_record(geometry, reference)
                          for geometry, reference in zip(geometries, references, strict=True)]}

    stage = Path(tempfile.mkdtemp(prefix=destination.name + ".incoming-", dir=destination.parent))
    (stage / "audio").mkdir()
    started = time.monotonic()
    working = None
    json_bytes = GM_FILES["json_bytes"]
    try:
        if provenance is not None:
            working = Path(tempfile.mkdtemp(prefix=provenance.name + ".incoming-", dir=provenance.parent))
        assets, waves = fit_assets(stage, working, geometries, references, args, started, recipe)
        (stage / "patch-metadata.json").write_bytes(metadata)
        (stage / "canvas-controls.bin").write_bytes(controls)
        ledger = json_bytes({"schema": 1, "patchesSha256": settings["patchesSha256"],
                             "canvasControlsSha256": settings["canvasControlsSha256"], "assets": assets})
        (stage / "sample-ledger.json").write_bytes(ledger)
        summary = {
            "waves": len(waves), "patches": PATCH_COUNT,
            "minimumFit": min(wave["fit"] for wave in waves),
            "maximumRmsDifference": max(abs(wave["referenceRms"] - wave["exportRms"]) for wave in waves),
            "aboveUnitySamples": sum(wave["clipSamples"] for wave in waves),
            "ledgerSha256": fit.sha256(ledger),
        }
        (stage / "preparation-receipt.json").write_bytes(json_bytes({
            "settings": settings, "summary": summary, "waves": waves,
        }))
        if time.monotonic() - started > FIT_SECONDS:
            raise RuntimeError("Canvas preparation exceeded its runtime budget")
        if sum(path.stat().st_size for path in stage.rglob("*") if path.is_file()) > OUTPUT_BUDGET:
            raise RuntimeError("Canvas cache exceeded its storage budget")
        if working is not None and sum(path.stat().st_size for path in working.iterdir()) > PROVENANCE_BUDGET:
            raise RuntimeError("Canvas provenance exceeded its storage budget")
        publish(stage, destination, working, provenance)
        return summary
    except Exception as error:
        (stage / "preparation-failure.json").write_bytes(json_bytes({"settings": settings, "error": str(error)}))
        raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("projection", type=Path)
    parser.add_argument("source", type=Path, help="Folder with the exact normalized Canvas inputs")
    parser.add_argument("destination", type=Path, nargs="?")
    parser.add_argument("--control", type=Path, help="Explicit verified Canvas control source")
    parser.add_argument("--wave", type=Path, help="Explicit verified Canvas wave source")
    parser.add_argument("--studio", type=Path, help="Explicit verified Studio source")
    parser.add_argument("--audit-only", action="store_true")
    parser.add_argument("--mode", choices=("residual", "approximation"), default="residual")
    parser.add_argument("--fit", choices=FIT_CHOICES, default="0.999")
    parser.add_argument("--seed", type=int, default=917)
    parser.add_argument("--skip-phase", action="store_true")
    parser.add_argument("--provenance-dir", type=Path)
    parser.add_argument("--minimum-free-bytes", type=int, default=0)
    warhol.add_arguments(parser)
    args = parser.parse_args()
    if (not args.audit_only and args.destination is None) or not (
        0 <= args.seed < 2**64 and args.minimum_free_bytes >= 0
    ):
        parser.error("Expected an output folder, a uint64 seed and a nonnegative storage floor")
    paths = (args.control, args.wave, args.studio)
    if any(path is not None for path in paths) and any(path is None for path in paths):
        parser.error("Provide --control, --wave and --studio together")
    try:
        print(json.dumps(prepare(args), indent=2))
    except subprocess.CalledProcessError as error:
        detail = error.stderr.decode("utf-8", "replace").strip()
        parser.exit(1, f"Canvas projection failed ({error.returncode}): {detail}\n")
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")
