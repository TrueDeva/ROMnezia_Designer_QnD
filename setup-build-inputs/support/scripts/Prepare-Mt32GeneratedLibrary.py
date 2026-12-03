"""Prepare LA Tones in a private generated sample cache."""

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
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
GM_FILES = runpy.run_path(str(HERE / "Prepare-Gm98GeneratedLibrary.py"))
METADATA = HERE.parent / "config/la-tones-factory-v1.json"
METADATA_SHA256 = "5047134e859b93329718538c141564ac16d45f295614e63124f54590dcc291f8"
FULL_METADATA = HERE.parent / "config/la-tones-full-v2.json"
FULL_METADATA_SHA256 = "1c376f13a01c1f2e444460bafd0491ab1f4978f2b56eeaab63a5bd2577dac074"
INPUT_PLACEMENT = "Roland-LA/MT-32/old-v1.07/"
RATE = 32_000
PCM_MAP_OFFSET = 0x3000
PCM_PAGE_FRAMES = 0x800
WAVE_COUNT = 28
PATCH_COUNT = 5
FRAME_COUNT = 133_120
PROJECTION_SECONDS = 30
DIAGNOSTIC_BUDGET = 16 * 1024
OUTPUT_BUDGET = 2 * 1024 * 1024
PROVENANCE_BUDGET = 6 * 1024 * 1024
SECONDS_BUDGET = 90


def sha(data):
    return hashlib.sha256(data).hexdigest()


def digest_file(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_sources(source):
    config = json.loads((HERE.parent / "config/owner-media-inputs-v1.json").read_bytes())
    inputs = {
        entry["filename"]: entry for entry in config["files"]
        if entry["placement"].startswith(INPUT_PLACEMENT)
    }
    if config["schema"] != 1 or set(inputs) != {"control.rom", "pcm.rom"}:
        raise ValueError("Missing pinned LA Tones source identities")
    digests = {}
    for filename, entry in inputs.items():
        path = source / filename
        if path.stat().st_size != entry["bytes"]:
            raise ValueError(f"Incorrect LA Tones source size: {filename}")
        digests[filename] = digest_file(path)
        if digests[filename] != entry["sha256"]:
            raise ValueError(f"Incorrect LA Tones source identity: {filename}")
    return digests


def read_metadata(control, complete):
    path, digest = (FULL_METADATA, FULL_METADATA_SHA256) if complete else (METADATA, METADATA_SHA256)
    wave_count, patch_count, frame_count = (128, 159, 841_728) if complete else (WAVE_COUNT, PATCH_COUNT, FRAME_COUNT)
    if not 0 < path.stat().st_size <= 64 * 1024:
        raise ValueError("Unexpected LA Tones metadata size")
    encoded = path.read_bytes()
    if sha(encoded) != digest:
        raise ValueError("LA Tones metadata does not match the catalog")
    metadata = json.loads(encoded)
    waves = metadata["mt32Waves"]
    if (metadata["schema"] != 1 or len(waves) != wave_count
            or len(metadata["patches"]) != patch_count):
        raise ValueError("Unexpected LA Tones metadata layout")
    geometry = {}
    for wave in sorted(waves, key=lambda entry: entry["id"]):
        wave_id = wave["id"]
        index = int(wave_id.rsplit("-", 1)[1])
        if wave_id != f"mt32-wave-{index:04d}" or not 0 <= index < 128 or index in geometry:
            raise ValueError("Invalid LA Tones wave identifier")
        address = PCM_MAP_OFFSET + 4 * index
        position, length_flags = control[address:address + 2]
        start = position * PCM_PAGE_FRAMES
        frames = PCM_PAGE_FRAMES << ((length_flags & 0x70) >> 4)
        loop = {"start": 0, "end": frames} if length_flags & 0x80 else None
        if wave["frames"] != frames or wave["loop"] != loop:
            raise ValueError(f"{wave_id} differs from the exact LA Tones control data")
        geometry[index] = {**wave, "sourceStartFrame": start}
    if sum(wave["frames"] for wave in geometry.values()) != frame_count:
        raise ValueError("Unexpected LA Tones projection frame count")
    return encoded, geometry, patch_count


def run_bounded(command, projection_size):
    limits = (projection_size, DIAGNOSTIC_BUDGET)
    deadline = time.monotonic() + PROJECTION_SECONDS
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child, \
            ThreadPoolExecutor(max_workers=2) as readers:
        tasks = {
            readers.submit(stream.read, limit + 1): index
            for index, (stream, limit) in enumerate(zip((child.stdout, child.stderr), limits, strict=True))
        }
        results = [b"", b""]
        try:
            for task in as_completed(tasks, timeout=PROJECTION_SECONDS):
                index = tasks[task]
                data = task.result()
                if len(data) > limits[index]:
                    raise ValueError("LA Tones projection exceeded its byte budget")
                results[index] = data
            code = child.wait(timeout=max(0, deadline - time.monotonic()))
        except (TimeoutError, subprocess.TimeoutExpired) as error:
            raise TimeoutError("LA Tones native projection timed out") from error
        finally:
            if child.poll() is None:
                child.kill()
    if code:
        raise subprocess.CalledProcessError(code, command, output=results[0], stderr=results[1])
    return results[0]


def read_projection(raw, geometry, projection_size, complete):
    if len(raw) != projection_size or raw[:8] != (b"QNLA3202" if complete else b"QNLA3201"):
        raise ValueError("Unexpected LA Tones projection format or size")
    if struct.unpack_from("<I", raw, 8)[0] != len(geometry):
        raise ValueError("Unexpected LA Tones projection wave count")
    offset = 12
    projected = []
    for expected, wave in geometry.items():
        index, frames = struct.unpack_from("<II", raw, offset)
        offset += 8
        if index != expected or frames != wave["frames"]:
            raise ValueError("LA Tones projection does not match the exact wave IDs and frames")
        sample_bytes = memoryview(raw)[offset:offset + 4 * frames]
        samples = np.frombuffer(sample_bytes, dtype="<f4")
        if not np.isfinite(samples).all() or np.max(np.abs(samples)) > 1.0:
            raise ValueError(f"Invalid native projection for {wave['id']}")
        projected.append(({**wave, "referenceFloat32Sha256": sha(sample_bytes)}, samples))
        offset += 4 * frames
    return projected


def fit_asset(wave, samples, args, recipe=None):
    frames = wave["frames"]
    loop = (0, frames) if wave["loop"] is not None else None
    edges = ((frames - 1, 0),) if loop else None
    reference = samples.astype(np.float64)
    seed = np.random.SeedSequence([args.seed, wave["sourceStartFrame"], frames, int(loop is not None)])
    rng = np.random.Generator(np.random.PCG64(seed))
    try:
        solve = warhol.fitter(fit.fit_wave, recipe)
        fitted = solve(reference, RATE, loop, args.fit, rng, args.mode, not args.skip_phase,
                       seam_edges=edges)
    except RuntimeError as error:
        raise RuntimeError(f"{wave['id']}: {error}") from error
    if fitted.output.shape != (frames,) or not np.isfinite(fitted.output).all():
        raise RuntimeError(f"Invalid generated LA Tones output for {wave['id']}")
    record = {**wave, **fitted.metrics}
    if loop:
        original = float(reference[0] - reference[-1])
        exported = float(fitted.output[0]) - float(fitted.output[-1])
        expected = original * fitted.metrics.get("rmsGain", 1.) if args.mode == "approximation" else 0.
        if abs(exported - expected) > 2e-6:
            raise RuntimeError(f"{wave['id']} did not preserve the native last-to-first loop boundary")
        record["seamEdges"] = [{"fromFrame": frames - 1, "toFrame": 0,
                                "referenceDelta": original, "exportDelta": exported}]
    return fitted, record


def publish(stage, destination, working, provenance):
    if os.path.lexists(destination) or (provenance is not None and os.path.lexists(provenance)):
        raise FileExistsError("A LA Tones output folder appeared during preparation")
    if working is not None:
        working.rename(provenance)
    try:
        stage.rename(destination)
    except OSError:
        if working is not None:
            provenance.rename(working)
        raise


def prepare(args):
    recipe = warhol.recipe_from_args(args)
    probe = args.projection.resolve(strict=True)
    source = args.source.resolve(strict=True)
    source_hashes = verify_sources(source)
    control = (source / "control.rom").read_bytes()
    if sha(control) != source_hashes["control.rom"]:
        raise ValueError("LA Tones control data changed during preparation")
    complete = args.full_bank
    metadata, geometry, patch_count = read_metadata(control, complete)
    projection_size = 12 + 8 * len(geometry) + 4 * sum(wave["frames"] for wave in geometry.values())
    projector_hash = digest_file(probe)
    raw = run_bounded([str(probe), "--project-mt32-full" if complete else "--project-mt32", str(source)], projection_size)
    if verify_sources(source) != source_hashes or digest_file(probe) != projector_hash:
        raise ValueError("The LA Tones projection inputs changed during preparation")
    projected = read_projection(raw, geometry, projection_size, complete)
    settings = {
        "family": "la-tones-full-v2" if complete else "la-tones-factory-v1",
        "mode": args.mode, "fit": args.fit, "seed": args.seed,
        "phasePass": not args.skip_phase, "workingRateFactor": fit.FACTOR,
        "retainWorkingPcm": args.provenance_dir is not None, "numpy": np.__version__,
        "sourceSha256": source_hashes, "patchesSha256": sha(metadata),
        "tools": {**{part.name: warhol.tool_digest(part, recipe) for part in
                  (Path(__file__), Path(fit.__file__), HERE / "Prepare-Gm98GeneratedLibrary.py")},
                  probe.name: projector_hash},
    }
    if recipe is not None:
        settings["audioWarhol"] = recipe
    if args.audit_only:
        return {"settings": settings, "patches": patch_count, "waves": [wave for wave, _ in projected]}

    destination = args.destination.resolve()
    provenance = args.provenance_dir.resolve() if args.provenance_dir is not None else None
    if os.path.lexists(args.destination) or destination.is_relative_to(source):
        raise ValueError("Choose a new LA Tones cache folder outside the owner inputs")
    if provenance is not None and (os.path.lexists(args.provenance_dir) or provenance.is_relative_to(source)
                                   or provenance.is_relative_to(destination)
                                   or destination.is_relative_to(provenance)):
        raise ValueError("Choose a fresh provenance folder outside the cache and owner inputs")

    destination.parent.mkdir(parents=True, exist_ok=True)
    output_budget = 8 * 1024 * 1024 if complete else OUTPUT_BUDGET
    provenance_budget = 32 * 1024 * 1024 if complete else PROVENANCE_BUDGET
    seconds_budget = 220 if complete else SECONDS_BUDGET
    budget = output_budget
    if provenance is not None:
        provenance.parent.mkdir(parents=True, exist_ok=True)
        if provenance.parent.stat().st_dev == destination.parent.stat().st_dev:
            budget += provenance_budget
        if shutil.disk_usage(provenance.parent).free < args.minimum_free_bytes + provenance_budget:
            raise OSError("Insufficient free space for LA Tones provenance")
    if shutil.disk_usage(destination.parent).free < args.minimum_free_bytes + budget:
        raise OSError("Insufficient free space for the LA Tones library")

    stage = Path(tempfile.mkdtemp(prefix=destination.name + ".incoming-", dir=destination.parent))
    (stage / "audio").mkdir()
    started = time.monotonic()
    assets, waves = [], []
    working = None
    try:
        if provenance is not None:
            working = Path(tempfile.mkdtemp(prefix=provenance.name + ".incoming-", dir=provenance.parent))
        for wave, samples in projected:
            if time.monotonic() - started > seconds_budget:
                raise RuntimeError("LA Tones preparation exceeded its runtime budget")
            fitted, record = fit_asset(wave, samples, args, recipe)
            name = wave["id"]
            path = f"audio/{name}.wav"
            encoded = GM_FILES["float_wave"](fitted.output, RATE)
            (stage / path).write_bytes(encoded)
            assets.append({"id": name, "path": path, "sha256": sha(encoded)})
            if recipe is not None:
                record.update(warhol.wave_receipt(fitted.output, encoded))
            if working is not None:
                saved = working / f"{name}.npy"
                np.save(saved, fitted.generated.astype("<f8", copy=False), allow_pickle=False)
                record["workingPcm"] = {"file": saved.name, "sha256": digest_file(saved),
                                        "sampleRate": RATE * fit.FACTOR}
            waves.append(record)

        (stage / "patch-metadata.json").write_bytes(metadata)
        ledger = GM_FILES["json_bytes"]({"schema": 1, "patchesSha256": sha(metadata), "assets": assets})
        (stage / "sample-ledger.json").write_bytes(ledger)
        summary = {
            "waves": len(waves), "patches": patch_count,
            "minimumFit": min(wave["fit"] for wave in waves),
            "maximumRmsDifference": max(abs(wave.get("referenceRms", 0.) - wave.get("exportRms", 0.))
                                        for wave in waves),
            "aboveUnitySamples": sum(wave["clipSamples"] for wave in waves),
            "ledgerSha256": sha(ledger),
        }
        (stage / "preparation-receipt.json").write_bytes(GM_FILES["json_bytes"]({
            "settings": settings, "summary": summary, "waves": waves,
        }))
        if time.monotonic() - started > seconds_budget:
            raise RuntimeError("LA Tones preparation exceeded its runtime budget")
        if sum(path.stat().st_size for path in stage.rglob("*") if path.is_file()) > output_budget:
            raise RuntimeError("LA Tones cache exceeded its storage budget")
        if working is not None and sum(path.stat().st_size for path in working.iterdir()) > provenance_budget:
            raise RuntimeError("LA Tones provenance exceeded its storage budget")
        publish(stage, destination, working, provenance)
        return summary
    except Exception as error:
        (stage / "preparation-failure.json").write_bytes(GM_FILES["json_bytes"]({
            "settings": settings, "error": str(error),
        }))
        raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("projection", type=Path, help="Built QnD native cache projection tool")
    parser.add_argument("source", type=Path, help="Folder with the exact LA Tones control and PCM files")
    parser.add_argument("destination", type=Path, nargs="?")
    parser.add_argument("--audit-only", action="store_true")
    parser.add_argument("--full-bank", action="store_true")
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
        parser.exit(1, f"LA Tones projection failed ({error.returncode}): {message}\n")
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")

