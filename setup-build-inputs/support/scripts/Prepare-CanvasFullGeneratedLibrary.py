"""Prepare a full Canvas child library from a verified v2 plan and owner projection."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack, contextmanager, nullcontext
from hashlib import file_digest, sha256
import json
import math
import os
from pathlib import Path
import re
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
os.environ["OPENBLAS_NUM_THREADS"] = "1"
import numpy as np

import CanvasFullNoiseFit as fit
import CanvasNoiseFit as legacy
import AudioWarholPreparation as warhol
from Gm98NoiseFit import FACTOR as WORKING_FACTOR


PLAN = runpy.run_path(str(HERE / "Plan-CanvasWaveFits.py"))
COMPATIBILITY = runpy.run_path(str(HERE / "Prepare-CanvasGeneratedLibrary.py"))
MODES = ("residual", "approximation")
JSON_LIMIT = 4 * 1024 * 1024
CONTROL_LIMIT = 64 * 1024 * 1024
FRAME_LIMIT = 1_048_576
TOTAL_FRAME_LIMIT = 42_000_000
ASSET_LIMIT = 5602
PATCH_LIMIT = 2838 + 89
DIAGNOSTIC_LIMIT = 16 * 1024
OUTPUT_LIMIT = 350 * 1024 * 1024
PROVENANCE_LIMIT = 2 * 1024 * 1024 * 1024
NPY_HEADER_LIMIT = 1024
ALLOCATION_MARGIN = 64 * 1024
PROJECTION_READ_SECONDS = 120
PREPARATION_SECONDS = 45 * 60


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest_file(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def digest(encoded):
    return sha256(encoded).hexdigest()


def sha256_argument(value):
    if not re.fullmatch("[a-f0-9]{64}", value):
        raise argparse.ArgumentTypeError("Expected a lowercase SHA-256")
    return value


def time_left(deadline):
    seconds = deadline - time.monotonic()
    if seconds <= 0:
        raise TimeoutError("Canvas preparation exceeded its time budget")
    return seconds


def read_plan(path, expected, owner_hashes):
    with path.open("rb") as source:
        encoded = source.read(PLAN["MAX_PLAN_BYTES"] + 1)
    require(len(encoded) <= PLAN["MAX_PLAN_BYTES"] and digest(encoded) == expected,
            "Canvas plan differs from its verified SHA-256")
    plan = json.loads(encoded)
    recipe = plan["recipe"]
    require(plan["schema"] == 1 and recipe["recipeVersion"] == 2 and plan.get("catalogueCoverage"),
            "Canvas preparation needs a catalogue-scoped v2 plan")
    exports = plan["exports"]
    require(isinstance(exports, list) and 0 < len(exports) <= len(MODES) and
            exports == [mode for mode in MODES if mode in exports], "Invalid Canvas plan exports")
    require(plan["ownerInputs"] == owner_hashes, "Canvas plan and owner inputs differ")
    require(recipe["fit"] in PLAN["DECIMAL_FITS"] and type(recipe["seed"]) is int and
            0 <= recipe["seed"] < 2**32 and type(recipe["checkPhase"]) is bool and
            recipe == PLAN["recipe_settings"](recipe["fit"], recipe["seed"], recipe["checkPhase"], 2),
            "Canvas plan needs the same pinned fitter and numerical runtime")

    jobs = {}
    frames = 0
    require(0 < len(plan["jobs"]) <= ASSET_LIMIT, "Canvas plan has an invalid job count")
    for job in plan["jobs"]:
        waveform = job["waveform"]
        identity = digest(PLAN["encode"](waveform))
        job_identity = bytes.fromhex(digest(PLAN["encode"]({"waveform": identity, "recipe": recipe})))
        asset_id = "canvas-wave-" + identity
        require(job["waveformSha256"] == identity and job["fitJobSha256"] == job_identity.hex() and
                job["seedWords"] == list(struct.unpack("<8I", job_identity)) and asset_id not in jobs,
                "Canvas plan waveform identity or fit seed differs")
        require(job["fitterBlocker"] is None and
                PLAN["unsupported_geometry"](waveform, 2) is None and
                type(waveform["frameCount"]) is int and waveform["frameCount"] <= FRAME_LIMIT and
                re.fullmatch("[a-f0-9]{64}", waveform["decodedPcmSha256"]),
                f"Unsupported waveform geometry: {asset_id}")
        geometry = fit.Geometry.from_waveform(asset_id, waveform)
        frames += geometry.frames
        jobs[asset_id] = (geometry, job)
    require(frames <= TOTAL_FRAME_LIMIT, "Canvas plan exceeds its point budget")
    return plan, jobs, frames


@contextmanager
def projection(command, deadline):
    with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)
                          ) as child, ThreadPoolExecutor(max_workers=2) as readers:
        diagnostics = readers.submit(child.stderr.read, DIAGNOSTIC_LIMIT + 1)

        def read(size):
            data = readers.submit(child.stdout.read, size).result(min(PROJECTION_READ_SECONDS, time_left(deadline)))
            if diagnostics.done():
                require(len(diagnostics.result()) <= DIAGNOSTIC_LIMIT, "Canvas projection emitted too much diagnostic text")
            if len(data) != size:
                result = child.wait(timeout=min(PROJECTION_READ_SECONDS, time_left(deadline)))
                if result:
                    detail = diagnostics.result(min(PROJECTION_READ_SECONDS, time_left(deadline)))
                    raise ValueError(f"Canvas projection failed ({result}): {detail.decode('utf-8', 'replace').strip()}")
                require(False, "Canvas projection stream ended early")
            return data

        try:
            yield read
            trailing = readers.submit(child.stdout.read, 1).result(min(PROJECTION_READ_SECONDS, time_left(deadline)))
            require(not trailing, "Canvas projection has trailing bytes")
            result = child.wait(timeout=min(PROJECTION_READ_SECONDS, time_left(deadline)))
            detail = diagnostics.result(min(PROJECTION_READ_SECONDS, time_left(deadline)))
            require(len(detail) <= DIAGNOSTIC_LIMIT, "Canvas projection emitted too much diagnostic text")
            if result:
                raise ValueError(f"Canvas projection failed ({result}): {detail.decode('utf-8', 'replace').strip()}")
        except (TimeoutError, subprocess.TimeoutExpired) as error:
            raise TimeoutError("Canvas native projection exceeded its time budget") from error
        finally:
            if child.poll() is None:
                child.kill()


def projection_roster(read, plan, jobs, metadata_pin, controls_pin):
    require(read(8) == b"QNDCFP2W", "Unexpected Canvas projection format")
    metadata_bytes, controls_bytes, asset_count = struct.unpack("<3I", read(12))
    require(0 < metadata_bytes <= JSON_LIMIT and 8 < controls_bytes <= CONTROL_LIMIT and asset_count == len(jobs),
            "Canvas projection exceeds its limits or differs from the fit plan")
    metadata = read(metadata_bytes)
    metadata_sha = digest(metadata)
    require(metadata_pin is None or metadata_sha == metadata_pin, "Canvas metadata differs from its verified SHA-256")
    parsed = json.loads(metadata)
    waves = [{"id": key, "frames": jobs[key][0].frames} for key in sorted(jobs)]
    require(parsed["schema"] == 1 and parsed["canvasWaves"] == waves,
            "Canvas projection wave roster differs from its fit plan")
    patch_rows = parsed["patches"]
    require(0 < len(patch_rows) <= PATCH_LIMIT, "Canvas projection patch roster exceeds its limits")
    patch_ids = [row["id"] for row in patch_rows]
    coverage = plan["catalogueCoverage"]
    require(len(set(patch_ids)) == len(patch_ids) == coverage["patches"] and
            digest(PLAN["encode"](sorted(patch_ids))) == coverage["patchIdsSha256"],
            "Canvas projection patch identifiers differ from its fit plan")
    controls = read(controls_bytes)
    controls_sha = digest(controls)
    require(controls.startswith(b"QNDCFUL2") and (controls_pin is None or controls_sha == controls_pin),
            "Canvas controls differ from their verified SHA-256")
    return metadata, metadata_sha, controls, controls_sha, waves, len(patch_ids)


def lock_destination(stack, path):
    lock_path = path.parent / ("." + path.name + ".prepare.lock")
    lock = stack.enter_context(lock_path.open("a+b"))
    lock.seek(0)
    try:
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError as error:
        raise OSError("Another preparation is using this Canvas destination") from error
    require(not os.path.lexists(path), "The Canvas destination already exists")


@contextmanager
def output_stage(path, minimum_free, budget, provenance, provenance_budget):
    require(not os.path.lexists(path) and (provenance is None or not os.path.lexists(provenance)),
            "Choose new Canvas library and provenance folders")
    path.parent.mkdir(parents=True, exist_ok=True)
    if provenance is not None:
        provenance.parent.mkdir(parents=True, exist_ok=True)
        if provenance.parent.stat().st_dev == path.parent.stat().st_dev:
            budget += provenance_budget
        else:
            require(shutil.disk_usage(provenance.parent).free >= minimum_free + provenance_budget,
                    "Insufficient free space for Canvas provenance")
    require(shutil.disk_usage(path.parent).free >= minimum_free + budget,
            "Insufficient free space for the Canvas child library")
    with ExitStack() as stack:
        lock_destination(stack, path)
        if provenance is not None:
            lock_destination(stack, provenance)
        stage = Path(stack.enter_context(tempfile.TemporaryDirectory(
            prefix=".canvas-full-", dir=path.parent))) / "library"
        stage.mkdir()
        (stage / "audio").mkdir()
        working = None
        if provenance is not None:
            working = Path(stack.enter_context(tempfile.TemporaryDirectory(
                prefix=".canvas-working-", dir=provenance.parent))) / "provenance"
            working.mkdir()
        yield stage, working
        COMPATIBILITY["publish"](stage, path, working, provenance)


def write_file(stage, name, data):
    with (stage / name).open("xb") as output:
        output.write(data)


def write_working_pcm(folder, geometry, points, minimum_free, remaining):
    extent = (geometry.frames - 1) * WORKING_FACTOR + 1
    require(points.shape == (extent,) and points.dtype == np.dtype("float64") and np.isfinite(points).all(),
            f"Invalid oversampled Canvas output: {geometry.asset_id}")
    maximum = points.nbytes + NPY_HEADER_LIMIT
    require(maximum <= remaining, "Canvas provenance exceeds its storage budget")
    require(shutil.disk_usage(folder).free >= minimum_free + maximum + ALLOCATION_MARGIN,
            "Canvas provenance reached its free-space floor")
    path = folder / (geometry.asset_id + ".npy")
    with path.open("xb") as output:
        np.save(output, points.astype("<f8", copy=False), allow_pickle=False)
    size = path.stat().st_size
    require(points.nbytes < size <= maximum, "Canvas provenance exceeds its per-wave extent")
    record = {
        "id": geometry.asset_id,
        "workingPcm": {"file": path.name, "sha256": digest_file(path),
                       "sampleRate": legacy.POINT_RATE * WORKING_FACTOR},
    }
    return record, size


def fit_asset(geometry, wave, seed_words, recipe, mode, *, retain_working=None,
              audio_warhol=None, warhol_waves=None):
    try:
        fitted = fit.fit_wave(geometry, wave, (mode,), fit=float(recipe["fit"]),
                             seed_words=seed_words, check_phase=recipe["checkPhase"],
                             audio_warhol=audio_warhol)[mode]
    except (ValueError, RuntimeError) as error:
        raise ValueError(f"{geometry.asset_id}: {error}") from error
    points = fitted.output
    require(points.shape == wave.shape and points.dtype == np.dtype("<f4") and np.isfinite(points).all(),
            f"Invalid fitted Canvas wave: {geometry.asset_id}")
    reference_rms = fitted.metrics["referenceRms"]
    export_rms = fitted.metrics["exportRms"]
    achieved_fit = fitted.metrics["exportReferenceFit"]
    approximation_fit = fitted.metrics["fit"]
    require(all(math.isfinite(value) for value in (reference_rms, export_rms, achieved_fit, approximation_fit)),
            f"Non-finite Canvas fit measurement: {geometry.asset_id}")
    if audio_warhol is None and mode == "approximation":
        require(achieved_fit >= float(recipe["fit"]), f"Below requested Canvas fit: {geometry.asset_id}")
    path = "audio/" + geometry.asset_id + ".wav"
    encoded = COMPATIBILITY["GM_FILES"]["float_wave"](points, legacy.POINT_RATE)
    if retain_working is not None:
        retain_working(geometry, fitted.generated)
    if warhol_waves is not None:
        names = ("retainedFit", "fit", "exportReferenceFit", "referenceRms", "exportRms")
        warhol_waves.append({"id": geometry.asset_id, **{name: fitted.metrics[name] for name in names},
                             **warhol.wave_receipt(points, encoded)})
    return (encoded, {"id": geometry.asset_id, "path": path, "sha256": digest(encoded)},
            achieved_fit, approximation_fit, abs(reference_rms - export_rms), fitted.metrics["clipSamples"])


def prepare(args, *, write_output=None, deadline=None):
    audio_warhol = warhol.recipe_from_args(args)
    deadline = min(deadline if deadline is not None else math.inf, time.monotonic() + PREPARATION_SECONDS)
    projector = args.projection.resolve(strict=True)
    require(digest_file(projector) == args.projection_sha256, "Canvas projector differs from its verified SHA-256")
    source = args.source.resolve(strict=True)
    plan_path = args.plan.resolve(strict=True)
    explicit = (args.control, args.wave, args.studio)
    owner_paths, owner_hashes = COMPATIBILITY["owner_inputs"](source, explicit)
    owner_hashes = dict(zip(PLAN["OWNER_INPUTS"], owner_hashes.values(), strict=True))
    plan, jobs, points = read_plan(plan_path, args.plan_sha256, owner_hashes)

    destination = provenance = None
    provenance_arg = getattr(args, "provenance_dir", None)
    require(provenance_arg is None or (not args.audit_only and write_output is None),
            "Canvas provenance requires a new on-disk library")
    require(not args.audit_only or write_output is None, "Audit-only cannot receive a Canvas output writer")
    if not args.audit_only:
        require(args.mode in plan["exports"], "Canvas output mode is outside the verified plan")
        require(args.metadata_sha256 is not None and args.controls_sha256 is not None,
                "Preparation requires independently verified metadata and controls SHA-256s")
    if not args.audit_only and write_output is None:
        destination = args.destination.resolve()
        inputs = [plan_path, projector, *(Path(path).resolve(strict=True) for path in owner_paths)]
        if all(path is None for path in explicit):
            inputs.append(source)
        require(not os.path.lexists(args.destination) and not any(
            COMPATIBILITY["overlaps"](destination, item) for item in inputs
        ), "Choose a new Canvas child library folder outside its inputs")
        if provenance_arg is not None:
            provenance = provenance_arg.resolve()
            require(not os.path.lexists(provenance_arg) and not any(
                COMPATIBILITY["overlaps"](provenance, item) for item in [destination, *inputs]
            ), "Choose a new Canvas provenance folder outside the library and inputs")
    budget = (4 * points + (44 + 16 * 1024) * len(jobs) +
              CONTROL_LIMIT + 3 * JSON_LIMIT + 4 * ALLOCATION_MARGIN)
    require(budget <= OUTPUT_LIMIT, "Canvas library exceeds its storage budget")
    provenance_budget = 0
    if provenance is not None:
        working_points = WORKING_FACTOR * (points - len(jobs)) + len(jobs)
        provenance_budget = 8 * working_points + (NPY_HEADER_LIMIT + 16 * 1024) * len(jobs)
        require(provenance_budget <= PROVENANCE_LIMIT, "Canvas provenance exceeds its storage budget")

    command = [projector, "--project-canvas-full", *owner_paths]
    output = (output_stage(destination, args.minimum_free_bytes, budget, provenance, provenance_budget)
              if destination else nullcontext((None, None)))
    with output as (stage, working):
        writer = (lambda name, data: write_file(stage, name, data)) if stage is not None else write_output
        sources = {} if writer is not None else None
        with projection(command, deadline) as read:
            metadata, metadata_sha, controls, controls_sha, waves, patches = projection_roster(
                read, plan, jobs, args.metadata_sha256, args.controls_sha256)
            summary = {"schema": 1, "family": "canvas-full-v2", "patches": patches, "waves": len(waves),
                       "sourcePoints": points, "patchMetadataSha256": metadata_sha,
                       "canvasFullControlsSha256": controls_sha, "planSha256": args.plan_sha256,
                       "projectorSha256": args.projection_sha256, "ownerInputs": owner_hashes}
            for entry in waves:
                asset_id = entry["id"]
                geometry, job = jobs[asset_id]
                require(struct.unpack("<I", read(4))[0] == geometry.frames,
                        f"Canvas projection changed waveform extent: {asset_id}")
                raw = read(geometry.frames * 4)
                require(digest(raw) == job["waveform"]["decodedPcmSha256"],
                        f"Canvas projection changed the source waveform: {asset_id}")
                require(np.isfinite(np.frombuffer(raw, dtype="<f4")).all(),
                        f"Non-finite source waveform: {asset_id}")
                if sources is not None:
                    sources[asset_id] = raw

        assets, provenance_waves = [], []
        warhol_waves = [] if audio_warhol is not None else None
        retained_bytes = 0

        def retain_working(geometry, points):
            nonlocal retained_bytes
            record, size = write_working_pcm(working, geometry, points, args.minimum_free_bytes,
                                             provenance_budget - retained_bytes)
            provenance_waves.append(record)
            retained_bytes += size

        working_output = {"retain_working": retain_working} if working is not None else {}
        smallest_fit, smallest_approximation, largest_rms_error, clipped = 1., 1., 0., 0
        if sources is not None:
            # Asset order belongs to the controls. Fit order belongs to the plan.
            for asset_id, (geometry, job) in jobs.items():
                time_left(deadline)
                raw = sources.pop(asset_id)
                if stage is not None:
                    require(shutil.disk_usage(stage).free >= args.minimum_free_bytes + len(raw) + ALLOCATION_MARGIN,
                            "Canvas preparation reached its free-space floor")
                encoded, asset, achieved, approximation, rms_error, clip_count = fit_asset(
                    geometry, np.frombuffer(raw, dtype="<f4"), job["seedWords"], plan["recipe"], args.mode,
                    audio_warhol=audio_warhol, warhol_waves=warhol_waves, **working_output)
                if stage is not None:
                    require(shutil.disk_usage(stage).free >= args.minimum_free_bytes + len(encoded) + ALLOCATION_MARGIN,
                            "Canvas preparation reached its free-space floor")
                writer(asset["path"], encoded)
                assets.append(asset)
                smallest_fit, largest_rms_error = min(smallest_fit, achieved), max(largest_rms_error, rms_error)
                smallest_approximation = min(smallest_approximation, approximation)
                clipped += clip_count
            assets.sort(key=lambda asset: asset["id"])

        require(digest_file(projector) == args.projection_sha256 and digest_file(plan_path) == args.plan_sha256 and
                all(digest_file(Path(path)) == sha for path, sha in zip(owner_paths, owner_hashes.values(), strict=True)),
                "Canvas inputs changed during preparation")
        time_left(deadline)
        if writer is not None:
            ledger = PLAN["encode"]({"schema": 1, "patchesSha256": metadata_sha,
                                     "canvasFullControlsSha256": controls_sha, "assets": assets})
            require(len(ledger) <= JSON_LIMIT, "Canvas ledger exceeds its storage budget")
            summary.update(mode=args.mode, minimumExportReferenceFit=smallest_fit,
                           minimumApproximationFit=smallest_approximation,
                           maximumAbsoluteRmsError=largest_rms_error, aboveUnitySamples=clipped,
                           ledgerSha256=digest(ledger), recipe=plan["recipe"])
            provenance_waves.sort(key=lambda wave: wave["id"])
            records = provenance_waves
            if warhol_waves is not None:
                summary["audioWarhol"] = audio_warhol
                working_by_id = {wave["id"]: wave for wave in provenance_waves}
                records = [dict(wave, **working_by_id.get(wave["id"], {}))
                           for wave in sorted(warhol_waves, key=lambda row: row["id"])]
            receipt = PLAN["encode"]({"summary": summary, "waves": records})
            require(len(receipt) <= JSON_LIMIT, "Canvas receipt exceeds its storage budget")
            if stage is not None:
                require(shutil.disk_usage(stage).free >= args.minimum_free_bytes +
                        len(metadata) + len(controls) + len(ledger) + len(receipt) + 4 * ALLOCATION_MARGIN,
                        "Canvas preparation reached its free-space floor")
            writer("patch-metadata.json", metadata)
            writer("canvas-full-controls.bin", controls)
            writer("sample-ledger.json", ledger)
            writer("preparation-receipt.json", receipt)
            if stage is not None:
                require(shutil.disk_usage(stage).free >= args.minimum_free_bytes,
                        "Canvas preparation exceeded the free-space floor")
            if working is not None:
                require(len(provenance_waves) == len(assets) and
                        shutil.disk_usage(working).free >= args.minimum_free_bytes,
                        "Canvas provenance is incomplete or exceeds the free-space floor")
        return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("projection", type=Path)
    parser.add_argument("source", type=Path, help="Folder containing the exact owner inputs")
    parser.add_argument("plan", type=Path, help="Verified full Canvas catalogue v2 fit plan")
    parser.add_argument("destination", type=Path, nargs="?", help="New Canvas child library folder")
    parser.add_argument("--projection-sha256", type=sha256_argument, required=True)
    parser.add_argument("--plan-sha256", type=sha256_argument, required=True)
    parser.add_argument("--metadata-sha256", type=sha256_argument)
    parser.add_argument("--controls-sha256", type=sha256_argument)
    parser.add_argument("--mode", choices=MODES, default="residual")
    warhol.add_arguments(parser)
    parser.add_argument("--control", type=Path, help="Explicit verified Canvas control source")
    parser.add_argument("--wave", type=Path, help="Explicit verified Canvas wave source")
    parser.add_argument("--studio", type=Path, help="Explicit verified Studio source")
    parser.add_argument("--provenance-dir", type=Path, help="New folder for the fitted oversampled working points")
    parser.add_argument("--minimum-free-bytes", type=int, default=0)
    parser.add_argument("--audit-only", action="store_true", help="Verify the source stream without fitting or writing")
    args = parser.parse_args()
    if args.minimum_free_bytes < 0:
        parser.error("The free-space floor must be nonnegative")
    if args.audit_only and (args.destination is not None or args.provenance_dir is not None):
        parser.error("Audit-only requires no output folders")
    if not args.audit_only and not all((args.destination, args.metadata_sha256, args.controls_sha256)):
        parser.error("Preparation requires a new destination and independently verified metadata and controls SHA-256s")
    paths = (args.control, args.wave, args.studio)
    if any(path is not None for path in paths) and any(path is None for path in paths):
        parser.error("Provide --control, --wave and --studio together")
    try:
        print(json.dumps(prepare(args), sort_keys=True, allow_nan=False))
    except (OSError, ValueError, RuntimeError, KeyError, TypeError) as error:
        parser.exit(1, f"Canvas preparation failed: {error}\n")


if __name__ == "__main__":
    main()
