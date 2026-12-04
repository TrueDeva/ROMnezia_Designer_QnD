"""Prepare the six authored Virtual Bank patches as a local generated sound bank."""

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
from hashlib import file_digest, sha256
import json
import os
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
GM_PREPARER = HERE / "Prepare-Gm98GeneratedLibrary.py"
GM_FILES = runpy.run_path(str(GM_PREPARER))
METADATA = HERE.parent / "config/virtual-bank-factory-v1.json"
METADATA_SHA256 = "cded5ff03e9bd915d404bece02a3ec088acea3c4505e7dd05ba14bdcd13551f6"
OWNER_ROSTER = HERE.parent / "config/owner-media-inputs-v1.json"
OWNER_PLACEMENTS = ("vsc55.dat", "vsc88.dat", "vsc88pro.dat", "VSC.vxd")
FIT_CHOICES = ("0.9", "0.99", "0.999", "0.999999999")
RATE = 22_050
WAVE_COUNT = 17
PATCH_COUNT = 6
REFERENCE_POINTS = 74_954
SOURCE_MAGIC = b"VSCWAVE1"
SOURCE_BYTES = 12 + 12 * WAVE_COUNT + REFERENCE_POINTS
# Match the playback verifier in src/Vsc32ControlProjection.h.
CONTROL_BYTES = 30_792
CONTROL_SHA256 = "36df25241d8c90bc7fdde5f1b09c8f40568e6f83f09af96eadd5ccff14dd17c1"
OUTPUT_BUDGET = 10 * 1024 * 1024
PROVENANCE_BUDGET = 4 * 1024 * 1024
DIAGNOSTIC_BUDGET = 16 * 1024
PROJECTION_SECONDS = 30
FIT_SECONDS = 90


def digest(data):
    return sha256(data).hexdigest()


def digest_file(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def owner_inputs(source, explicit=(None, None, None, None)):
    roster = json.loads(OWNER_ROSTER.read_bytes())
    entries = {entry["placement"]: entry for entry in roster["files"]
               if entry["placement"] in OWNER_PLACEMENTS}
    if roster["schema"] != 1 or set(entries) != set(OWNER_PLACEMENTS):
        raise ValueError("Missing exact Virtual Bank input identities")
    if any(path is not None for path in explicit):
        if any(path is None for path in explicit):
            raise ValueError("Provide all four explicit Virtual Bank input paths")
        paths = [path.resolve(strict=True) for path in explicit]
    else:
        paths = [source / name for name in OWNER_PLACEMENTS]
    pins = {}
    for placement, path in zip(OWNER_PLACEMENTS, paths, strict=True):
        entry = entries[placement]
        if path.stat().st_size != entry["bytes"] or digest_file(path) != entry["sha256"]:
            raise ValueError(f"Virtual Bank source identity differs: {entry['filename']}")
        pins[entry["filename"]] = entry["sha256"]
    return [str(path) for path in paths], pins


def read_metadata(encoded):
    if digest(encoded) != METADATA_SHA256:
        raise ValueError("Virtual Bank metadata differs from the exact factory catalog")
    document = json.loads(encoded)
    waves = document["vscWaves"]
    coords = [(wave["profile"], wave["offset"], wave["frames"]) for wave in waves]
    if (document["schema"] != 1 or len(document["patches"]) != PATCH_COUNT
            or len(waves) != WAVE_COUNT or sum(wave["frames"] for wave in waves) != REFERENCE_POINTS
            or coords != sorted(set(coords))):
        raise ValueError("Unexpected Virtual Bank projection roster")
    for wave in waves:
        profile, offset, frames = wave["profile"], wave["offset"], wave["frames"]
        start, end = wave["loop"]["start"], wave["loop"]["end"]
        if (profile not in (0, 1, 2) or wave["id"] != f"vsc-wave-{profile}-{offset:08x}"
                or not 0 <= start < end == frames - 1):
            raise ValueError(f"Invalid Virtual Bank wave description: {wave['id']}")
    return waves


def run_projection(command, limit):
    deadline = time.monotonic() + PROJECTION_SECONDS
    with subprocess.Popen(
        command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    ) as child, ThreadPoolExecutor(max_workers=2) as readers:
        limits = (limit, DIAGNOSTIC_BUDGET)
        tasks = {readers.submit(stream.read, size + 1): index
                 for index, (stream, size) in enumerate(zip((child.stdout, child.stderr), limits, strict=True))}
        results = [b"", b""]
        try:
            for task in as_completed(tasks, timeout=PROJECTION_SECONDS):
                index = tasks[task]
                data = task.result()
                if len(data) > limits[index]:
                    raise ValueError("Virtual Bank projection exceeded its byte budget")
                results[index] = data
            code = child.wait(timeout=max(.01, deadline - time.monotonic()))
        except (TimeoutError, subprocess.TimeoutExpired) as error:
            raise TimeoutError("Virtual Bank native projection timed out") from error
        finally:
            if child.poll() is None:
                child.kill()
    if code:
        raise subprocess.CalledProcessError(code, command, stderr=results[1])
    return results[0]


def read_projection(raw, waves):
    if (len(raw) != SOURCE_BYTES or raw[:8] != SOURCE_MAGIC
            or struct.unpack_from("<I", raw, 8)[0] != WAVE_COUNT):
        raise ValueError("Unexpected Virtual Bank source stream format")
    projected = []
    offset = 12
    for wave in waves:
        profile, start, frames = struct.unpack_from("<III", raw, offset)
        if (profile, start, frames) != (wave["profile"], wave["offset"], wave["frames"]):
            raise ValueError(f"Virtual Bank source order or span differs: {wave['id']}")
        offset += 12
        native = memoryview(raw)[offset:offset + frames]
        # The source pipe is signed int8. All output and retained work comes
        # from fitting oversampled noise; the comparator stays in memory.
        reference = np.frombuffer(native, dtype=np.int8).astype(np.float64) / 128.
        projected.append(({**wave, "referenceSigned8Sha256": digest(native)}, reference))
        offset += frames
    return projected


def fit_asset(wave, reference, args, recipe=None):
    start = wave["loop"]["start"]
    end = wave["loop"]["end"]
    required = float(args.fit)
    seed = np.random.SeedSequence([args.seed, wave["profile"], wave["offset"], wave["frames"]])
    rng = np.random.Generator(np.random.PCG64(seed))
    try:
        solve = warhol.fitter(fit.fit_wave, recipe)
        result = solve(reference, RATE, (start, end), required, rng, args.mode, not args.skip_phase)
    except RuntimeError as error:
        raise RuntimeError(f"{wave['id']}: {error}") from error
    output = result.output
    metrics = result.metrics
    if (output.shape != reference.shape or output.dtype != np.dtype("<f4") or not np.isfinite(output).all()
            or (recipe is None and (metrics["fit"] < required or metrics["exactNull"] or metrics["nearNull"]))
            or abs(metrics["exportRms"] - metrics["referenceRms"]) > 1e-7):
        raise RuntimeError(f"Invalid generated Virtual Bank output: {wave['id']}")
    energy = fit.norm_squared(reference)
    achieved = 1 - fit.norm_squared(reference - output) / energy if energy else 1.
    if recipe is None and args.mode == "approximation" and achieved < required:
        raise RuntimeError(f"{wave['id']}: level-matched approximation is below {required}")
    native_delta = float(reference[end] - reference[start])
    expected_delta = native_delta if args.mode == "approximation" else 0.
    actual_delta = float(output[end]) - float(output[start])
    guard_error = abs(actual_delta / metrics["rmsGain"] - expected_delta)
    if guard_error > 2e-6:
        raise RuntimeError(f"{wave['id']}: native guard edge did not survive fitting")
    return result, {**wave, **metrics, "exportReferenceFit": achieved,
                    "nativeGuardDelta": native_delta, "exportGuardDelta": actual_delta,
                    "guardErrorBeforeRmsMatching": guard_error}


def overlaps(left, right):
    return left.is_relative_to(right) or right.is_relative_to(left)


def output_paths(args, owner_locations):
    destination = args.destination.resolve()
    provenance = args.provenance_dir.resolve() if args.provenance_dir is not None else None
    if os.path.lexists(args.destination) or any(overlaps(destination, owner) for owner in owner_locations):
        raise ValueError("Choose a new Virtual Bank folder outside the owner inputs")
    if provenance is not None and (os.path.lexists(args.provenance_dir) or overlaps(provenance, destination)
                                   or any(overlaps(provenance, owner) for owner in owner_locations)):
        raise ValueError("Choose a fresh provenance folder outside the library and owner inputs")
    destination.parent.mkdir(parents=True, exist_ok=True)
    budget = OUTPUT_BUDGET
    if provenance is not None:
        provenance.parent.mkdir(parents=True, exist_ok=True)
        if provenance.parent.stat().st_dev == destination.parent.stat().st_dev:
            budget += PROVENANCE_BUDGET
        if shutil.disk_usage(provenance.parent).free < args.minimum_free_bytes + PROVENANCE_BUDGET:
            raise OSError("Insufficient free space for Virtual Bank provenance")
    if shutil.disk_usage(destination.parent).free < args.minimum_free_bytes + budget:
        raise OSError("Insufficient free space for Virtual Bank preparation")
    return destination, provenance


def publish(stage, destination, working, provenance):
    if os.path.lexists(destination) or (provenance is not None and os.path.lexists(provenance)):
        raise FileExistsError("A Virtual Bank output folder appeared during preparation")
    if working is not None:
        working.rename(provenance)
    try:
        stage.rename(destination)
    except OSError:
        if working is not None:
            provenance.rename(working)
        raise


def fit_assets(stage, working, projected, args, started, recipe=None):
    assets, waves = [], []
    for wave, reference in projected:
        if time.monotonic() - started > FIT_SECONDS:
            raise RuntimeError("Virtual Bank preparation exceeded its runtime budget")
        fitted, record = fit_asset(wave, reference, args, recipe)
        name = wave["id"]
        route = f"audio/{name}.wav"
        encoded = GM_FILES["float_wave"](fitted.output, RATE)
        (stage / route).write_bytes(encoded)
        assets.append({"id": name, "path": route, "sha256": digest(encoded)})
        if recipe is not None:
            record.update(warhol.wave_receipt(fitted.output, encoded))
        if working is not None:
            path = working / f"{name}.npy"
            np.save(path, fitted.generated.astype("<f8", copy=False), allow_pickle=False)
            record["workingPcm"] = {"file": path.name, "sha256": digest_file(path),
                                    "sampleRate": RATE * fit.FACTOR}
        waves.append(record)
    return assets, waves


def prepare(args):
    recipe = warhol.recipe_from_args(args)
    probe = args.projection.resolve(strict=True)
    source = args.source.resolve(strict=True)
    explicit = (args.vsc55, args.vsc88, args.vsc88pro, args.driver)
    paths, source_hashes = owner_inputs(source, explicit)
    if not args.audit_only:
        locations = tuple(map(Path, paths)) if args.vsc55 is not None else (source,)
        destination, provenance = output_paths(args, locations)
    metadata = METADATA.read_bytes()
    waves = read_metadata(metadata)
    probe_hash = digest_file(probe)
    controls = run_projection([str(probe), "--virtual-control", *paths], CONTROL_BYTES)
    if len(controls) != CONTROL_BYTES or digest(controls) != CONTROL_SHA256:
        raise ValueError("Virtual Bank controls differ from the exact Factory projection")
    raw = run_projection([str(probe), "--stream-virtual-waves", *paths], SOURCE_BYTES)
    if owner_inputs(source, explicit) != (paths, source_hashes) or digest_file(probe) != probe_hash:
        raise ValueError("Virtual Bank projection inputs changed during preparation")
    projected = read_projection(raw, waves)
    settings = {
        "family": "virtual-bank-factory-v1", "mode": args.mode, "fit": float(args.fit), "seed": args.seed,
        "phasePass": not args.skip_phase, "retainWorkingPcm": args.provenance_dir is not None,
        "workingRateFactor": fit.FACTOR, "numpy": np.__version__, "sourceSha256": source_hashes,
        "sourceWireSha256": digest(raw), "patchesSha256": METADATA_SHA256,
        "virtualControlsSha256": CONTROL_SHA256,
        "tools": {**{part.name: warhol.tool_digest(part, recipe)
                     for part in (Path(__file__), Path(fit.__file__), GM_PREPARER)},
                  probe.name: probe_hash},
    }
    if recipe is not None:
        settings["audioWarhol"] = recipe
    if args.audit_only:
        return {"settings": settings, "patches": PATCH_COUNT, "waves": [wave for wave, _ in projected]}

    stage = Path(tempfile.mkdtemp(prefix=destination.name + ".incoming-", dir=destination.parent))
    (stage / "audio").mkdir()
    started = time.monotonic()
    working = None
    json_bytes = GM_FILES["json_bytes"]
    try:
        if provenance is not None:
            working = Path(tempfile.mkdtemp(prefix=provenance.name + ".incoming-", dir=provenance.parent))
        assets, receipts = fit_assets(stage, working, projected, args, started, recipe)
        (stage / "patch-metadata.json").write_bytes(metadata)
        (stage / "virtual-controls.bin").write_bytes(controls)
        ledger = json_bytes({"schema": 1, "patchesSha256": METADATA_SHA256,
                             "virtualControlsSha256": settings["virtualControlsSha256"], "assets": assets})
        (stage / "sample-ledger.json").write_bytes(ledger)
        summary = {
            "waves": len(receipts), "patches": PATCH_COUNT,
            "minimumFit": min(row["fit"] for row in receipts),
            "maximumRmsDifference": max(abs(row["referenceRms"] - row["exportRms"]) for row in receipts),
            "maximumGuardError": max(row["guardErrorBeforeRmsMatching"] for row in receipts),
            "aboveUnitySamples": sum(row["clipSamples"] for row in receipts),
            "ledgerSha256": digest(ledger),
        }
        (stage / "preparation-receipt.json").write_bytes(json_bytes({
            "settings": settings, "summary": summary, "waves": receipts,
        }))
        if time.monotonic() - started > FIT_SECONDS:
            raise RuntimeError("Virtual Bank preparation exceeded its runtime budget")
        if sum(path.stat().st_size for path in stage.rglob("*") if path.is_file()) > OUTPUT_BUDGET:
            raise RuntimeError("Virtual Bank library exceeded its storage budget")
        if working is not None and sum(path.stat().st_size for path in working.iterdir()) > PROVENANCE_BUDGET:
            raise RuntimeError("Virtual Bank provenance exceeded its storage budget")
        publish(stage, destination, working, provenance)
        return summary
    except Exception as error:
        (stage / "preparation-failure.json").write_bytes(json_bytes({"settings": settings, "error": str(error)}))
        raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("projection", type=Path)
    parser.add_argument("source", type=Path, help="Folder with the exact normalized Virtual Bank inputs")
    parser.add_argument("destination", type=Path, nargs="?")
    parser.add_argument("--vsc55", type=Path, help="Explicit verified 55 profile source")
    parser.add_argument("--vsc88", type=Path, help="Explicit verified 88 profile source")
    parser.add_argument("--vsc88pro", type=Path, help="Explicit verified expanded 88 profile source")
    parser.add_argument("--driver", type=Path, help="Explicit verified driver data file")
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
    explicit = (args.vsc55, args.vsc88, args.vsc88pro, args.driver)
    if any(path is not None for path in explicit) and any(path is None for path in explicit):
        parser.error("Provide --vsc55, --vsc88, --vsc88pro and --driver together")
    try:
        print(json.dumps(prepare(args), indent=2))
    except subprocess.CalledProcessError as error:
        detail = error.stderr.decode("utf-8", "replace").strip()
        parser.exit(1, f"Virtual Bank projection failed ({error.returncode}): {detail}\n")
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")
