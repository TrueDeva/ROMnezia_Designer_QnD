"""Prepare the full Virtual Bank generated library from verified owner media."""

import argparse
from collections import Counter
from contextlib import ExitStack
from hashlib import file_digest, sha256
import json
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
import VirtualFullNoiseFit as fitter
import AudioWarholPreparation as warhol


V1 = runpy.run_path(str(HERE / "Prepare-VirtualBankGeneratedLibrary.py"))
DRIVER = runpy.run_path(str(HERE / "Project-VirtualBankDriverTables.py"))
MAP = HERE.parent / "config/virtual-bank-full-v2.json"
FAMILY = "virtual-bank-full-v2"
SOURCE_MAGIC = b"QNDVRAW2"
CONTROL_MAGIC = b"QNDVSC02"
MODES = ("residual", "approximation")
FIT_CHOICES = V1["FIT_CHOICES"]
DESCRIPTORS = Counter({0: 563, 1: 888, 2: 1110})
GROUPS = Counter({0: 840, 2: 161})
ROUTES = Counter({"melodic": 1794, "kit": 51})
FRAMES = 3_507_893
CONTROL_LIMIT = 2 * 1024 * 1024
MAP_LIMIT = 2 * 1024 * 1024
OUTPUT_LIMIT = 28 * 1024 * 1024
PROVENANCE_LIMIT = 120 * 1024 * 1024
PREPARATION_SECONDS = 240
ALLOCATION_MARGIN = 64 * 1024
HEX = re.compile("[0-9a-f]{64}")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return sha256(data).hexdigest()


def digest_file(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def encode(value):
    return (json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True, allow_nan=False)
            + "\n").encode("ascii")


def hex_argument(value):
    if not HEX.fullmatch(value):
        raise argparse.ArgumentTypeError("Expected a lowercase SHA-256")
    return value


def number(value, minimum, maximum):
    return type(value) is int and minimum <= value <= maximum


def recipe_for(seed):
    return {
        "version": "virtual-full-native-v2",
        "rootSeed": seed,
        "workingRateFactor": fitter.core.FACTOR,
        "phaseCheck": True,
        "fitterSha256": warhol.tool_digest(fitter.__file__),
        "commonCoreSha256": warhol.tool_digest(fitter.core.__file__),
        "python": ".".join(str(value) for value in sys.version_info[:3]),
        "numpy": np.__version__,
    }


def waveform_for(asset):
    return {
        "frames": asset["frames"], "sampleRate": asset["sampleRate"], "loopLength": asset["loopLength"],
        "loopMode": asset["loopMode"], "float32Sha256": asset["sourceFloat32Sha256"],
        "phaseLaw": "q15-subtract-loopdelta", "interpolationLaw": "d4e10-signed8-q15",
        "terminalLaw": "control-tick-one-shot" if asset["loopMode"] == 2 else "none",
    }


def read_map(path, expected, owner_hashes):
    with path.open("rb") as source:
        encoded = source.read(MAP_LIMIT + 1)
    require(len(encoded) <= MAP_LIMIT and digest(encoded) == expected,
            "Virtual Bank map differs from its verified SHA-256")
    catalog = json.loads(encoded)
    require(catalog["schema"] == 2 and catalog["family"] == FAMILY and catalog["ownerInputs"] == owner_hashes,
            "Virtual Bank map differs from the expected family or owner inputs")
    require(catalog["fitRecipe"] == recipe_for(917),
            "Virtual Bank map needs its verified fitter and numerical runtime")

    assets, seen, groups = {}, set(), Counter()
    for asset in catalog["assets"]:
        identity = digest(encode(waveform_for(asset)))
        key = asset["id"]
        require(key == "vsc-wave-" + identity == "vsc-wave-" + asset["waveformSha256"] and key not in assets,
                "Virtual Bank waveform identity is invalid or repeated")
        require(HEX.fullmatch(asset["sourceFloat32Sha256"]) and HEX.fullmatch(asset["sourceSigned8Sha256"])
                and number(asset["guardDeltaSigned8"], -255, 255), f"Invalid Virtual Bank source hash: {key}")
        geometry = fitter.Geometry.from_waveform(key, waveform_for(asset))
        coordinates = asset["descriptors"]
        require(coordinates and coordinates == sorted(coordinates), f"Unordered Virtual Bank descriptor map: {key}")
        for profile, sample in coordinates:
            require(number(profile, 0, 2) and number(sample, 0, 65534) and (profile, sample) not in seen,
                    f"Invalid or repeated Virtual Bank descriptor: {key}")
            seen.add((profile, sample))
        groups[geometry.mode] += 1
        assets[key] = geometry, asset
    require(groups == GROUPS and Counter(profile for profile, _ in seen) == DESCRIPTORS
            and sum(geometry.frames for geometry, _ in assets.values()) == FRAMES,
            "Virtual Bank waveform coverage differs from the verified map")

    ids = [route["id"] for route in catalog["routes"]]
    require(ids == sorted(set(ids)) and Counter(route["kind"] for route in catalog["routes"]) == ROUTES
            and len(set(catalog["unavailable"])) == 2 and not set(ids).intersection(catalog["unavailable"]),
            "Virtual Bank catalog coverage differs from the verified map")
    for item in catalog["routes"]:
        require(item["id"].startswith("roland.vsc32.") and number(item["profile"], 0, 2)
                and number(item["bank"], 0, 127) and number(item["program"], 0, 127),
                "Invalid Virtual Bank catalog route")
    return catalog, assets


def metadata_for(catalog):
    assets = [{"id": asset["id"], "frames": asset["frames"]} for asset in catalog["assets"]]
    return encode({"schema": 1, "vscWaves": assets, "patches": catalog["routes"]})


def source_points(wire, assets):
    expected = SOURCE_MAGIC + struct.pack("<I", len(assets))
    require(len(wire) == 12 + 28 * len(assets) + FRAMES and wire[:12] == expected,
            "Virtual Bank source stream has the wrong header or extent")
    cursor = 12
    for geometry, asset in assets.values():
        profile, sample, _, frames, length, mode, attack_end = struct.unpack_from("<7I", wire, cursor)
        require([profile, sample] == asset["descriptors"][0]
                and (frames, length, mode, attack_end) == (geometry.frames, geometry.loop_length, geometry.mode, 0),
                f"Virtual Bank source descriptor differs: {geometry.asset_id}")
        cursor += 28
        raw = memoryview(wire)[cursor:cursor + frames]
        cursor += frames
        require(digest(raw) == asset["sourceSigned8Sha256"],
                f"Virtual Bank signed-byte points differ: {geometry.asset_id}")
        points = np.frombuffer(raw, dtype=np.int8).astype("<f4") / np.float32(128)
        require(digest(points.tobytes()) == asset["sourceFloat32Sha256"],
                f"Virtual Bank reference points differ: {geometry.asset_id}")
        require(float(points[geometry.guard]) - float(points[geometry.boundary]) == asset["guardDeltaSigned8"] / 128,
                f"Virtual Bank native boundary differs: {geometry.asset_id}")
        yield geometry, asset, points


def fit_asset(geometry, asset, points, recipe, fit, mode, audio_warhol=None):
    job = digest(encode({"waveformSha256": asset["waveformSha256"], "recipe": recipe, "fit": fit}))
    seed_words = struct.unpack("<8I", bytes.fromhex(job))
    try:
        fitted = fitter.fit_wave(geometry, points, (mode,), fit=float(fit), seed_words=seed_words,
                                 check_phase=recipe["phaseCheck"], audio_warhol=audio_warhol)[mode]
    except (ValueError, RuntimeError) as error:
        raise ValueError(f"{geometry.asset_id}: {error}") from error
    metrics = fitted.metrics
    require((audio_warhol is not None or metrics["fit"] >= float(fit))
            and abs(metrics["exportRms"] - metrics["referenceRms"]) <= 1e-7,
            f"Virtual Bank fitted wave missed its fit or level: {geometry.asset_id}")
    data = V1["GM_FILES"]["float_wave"](fitted.output, fitter.RATE)
    path = f"audio/{geometry.asset_id}.wav"
    ledger = {"id": geometry.asset_id, "path": path, "sha256": digest(data)}
    receipt = {"id": geometry.asset_id, "fitJobSha256": job, "sourceFloat32Sha256": asset["sourceFloat32Sha256"],
               "outputFloat32Sha256": digest(fitted.output.tobytes()), **metrics}
    if audio_warhol is not None:
        receipt["outputWaveSha256"] = ledger["sha256"]
    return data, ledger, receipt, fitted.generated


def reserve(folder, minimum_free, budget):
    require(shutil.disk_usage(folder).free >= minimum_free + budget,
            "Virtual Bank preparation reached its free-space floor")


def stage_folder(stack, path, prefix):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix=prefix, dir=path.parent)))
    stage = temporary / "stage"
    stage.mkdir()
    return stage


def write_stage(stage, name, data, minimum_free):
    reserve(stage, minimum_free, len(data) + ALLOCATION_MARGIN)
    with (stage / name).open("xb") as stream:
        stream.write(data)


def write_provenance(working, geometry, generated, minimum_free, remaining):
    factor = fitter.core.FACTOR
    extent = geometry.frames * factor if geometry.mode == 2 else (geometry.frames - 1) * factor + 1
    require(generated.shape == (extent,) and generated.dtype == np.dtype("<f8") and np.isfinite(generated).all()
            and generated.nbytes + 512 <= remaining, "Virtual Bank provenance exceeds its point or byte budget")
    reserve(working, minimum_free, generated.nbytes + ALLOCATION_MARGIN)
    path = working / (geometry.asset_id + ".npy")
    with path.open("xb") as stream:
        np.save(stream, generated, allow_pickle=False)
    record = {"file": path.name, "sha256": digest_file(path), "sampleRate": fitter.RATE * factor}
    return record, path.stat().st_size


def prepare(args, *, write_output=None):
    audio_warhol = warhol.recipe_from_args(args)
    started = time.monotonic()
    probe = args.projection.resolve(strict=True)
    source = args.source.resolve(strict=True)
    map_path = args.map.resolve(strict=True)
    require(digest_file(probe) == args.projection_sha256, "Virtual Bank projector differs from its verified SHA-256")
    explicit = (args.vsc55, args.vsc88, args.vsc88pro, args.driver)
    paths, pins = V1["owner_inputs"](source, explicit)
    catalog, assets = read_map(map_path, args.map_sha256, pins)
    require(args.minimum_free_bytes >= 0 and number(args.seed, 0, 2**64 - 1) and args.fit in FIT_CHOICES
            and args.mode in MODES, "Invalid Virtual Bank preparation settings")
    require(not args.audit_only or (write_output is None and args.destination is None and args.provenance_dir is None),
            "Audit-only cannot write a Virtual Bank library")
    require(args.audit_only or args.controls_sha256 is not None,
            "Virtual Bank preparation needs an independently verified controls SHA-256")
    require(args.audit_only or (args.destination is None) != (write_output is None),
            "Choose one Virtual Bank destination or writer")
    require(args.provenance_dir is None or args.destination is not None,
            "Virtual Bank provenance requires its own on-disk destination")
    destination = args.destination.resolve() if args.destination is not None else None
    provenance = args.provenance_dir.resolve() if args.provenance_dir is not None else None
    inputs = [probe, map_path, *(Path(path) for path in paths)]
    if all(path is None for path in explicit):
        inputs.append(source)
    for original, output in zip((args.destination, args.provenance_dir), (destination, provenance), strict=True):
        if output is not None:
            require(not os.path.lexists(original) and not any(V1["overlaps"](output, item) for item in inputs),
                    "Choose a new Virtual Bank output folder outside its inputs and other outputs")
            inputs.append(output)

    run_projection = V1["run_projection"]
    controls = run_projection([str(probe), "--virtual-full-controls", *paths], CONTROL_LIMIT)
    control_sha = digest(controls)
    require(controls.startswith(CONTROL_MAGIC)
            and (args.controls_sha256 is None or args.controls_sha256 == control_sha),
            "Virtual Bank controls differ from their verified SHA-256")
    wire = run_projection([str(probe), "--stream-virtual-full-waves", *paths], 12 + 28 * len(assets) + FRAMES)
    metadata = metadata_for(catalog)
    metadata_sha = digest(metadata)
    summary = {"schema": 1, "family": FAMILY, "patches": len(catalog["routes"]), "waves": len(assets),
               "sourcePoints": FRAMES, "patchMetadataSha256": metadata_sha, "virtualControlsSha256": control_sha,
               "mapSha256": args.map_sha256, "projectorSha256": args.projection_sha256, "ownerInputs": pins}

    def verify_inputs():
        require(digest_file(probe) == args.projection_sha256 and digest_file(map_path) == args.map_sha256
                and V1["owner_inputs"](source, explicit) == (paths, pins),
                "Virtual Bank preparation inputs changed")

    if args.audit_only:
        for _ in source_points(wire, assets):
            pass
        verify_inputs()
        return summary

    with ExitStack() as stack:
        stage = working = None
        if destination is not None:
            stage = stage_folder(stack, destination, ".virtual-full-")
            (stage / "audio").mkdir()
            reserve(stage, args.minimum_free_bytes, OUTPUT_LIMIT)
            if provenance is not None:
                working = stage_folder(stack, provenance, ".virtual-provenance-")
                reserve(working, args.minimum_free_bytes, PROVENANCE_LIMIT)
                if stage.stat().st_dev == working.stat().st_dev:
                    reserve(stage, args.minimum_free_bytes, OUTPUT_LIMIT + PROVENANCE_LIMIT)
            write_output = lambda name, data: write_stage(stage, name, data, args.minimum_free_bytes)

        recipe = {**catalog["fitRecipe"], "rootSeed": args.seed}
        assets_written, receipts = [], []
        total_bytes = provenance_bytes = 0
        for geometry, asset, points in source_points(wire, assets):
            require(time.monotonic() - started < PREPARATION_SECONDS, "Virtual Bank preparation exceeded its time budget")
            data, entry, receipt, generated = fit_asset(geometry, asset, points, recipe, args.fit, args.mode, audio_warhol)
            total_bytes += len(data)
            require(total_bytes <= OUTPUT_LIMIT, "Virtual Bank library exceeds its byte budget")
            write_output(entry["path"], data)
            if working is not None:
                info, size = write_provenance(working, geometry, generated, args.minimum_free_bytes,
                                              PROVENANCE_LIMIT - provenance_bytes)
                receipt["workingPcm"] = info
                provenance_bytes += size
            assets_written.append(entry)
            receipts.append(receipt)

        driver = Path(paths[-1])
        voice = DRIVER["project_driver_tables"](driver)
        system = DRIVER["project_system_tables"](driver)
        ledger = encode({"schema": 1, "patchesSha256": metadata_sha,
                         "virtualControlsSha256": control_sha, "assets": assets_written})
        summary.update(
            mode=args.mode, fit=args.fit, recipe=recipe, ledgerSha256=digest(ledger), sourceWireSha256=digest(wire),
            minimumApproximationFit=min(row["fit"] for row in receipts),
            maximumAbsoluteRmsError=max(abs(row["referenceRms"] - row["exportRms"]) for row in receipts),
            aboveUnitySamples=sum(row["clipSamples"] for row in receipts))
        if audio_warhol is not None:
            summary["audioWarhol"] = audio_warhol
        files = {"virtual-controls.bin": controls, "patch-metadata.json": metadata,
                 "sample-ledger.json": ledger, "virtual-driver-tables.bin": voice, "virtual-driver-system.bin": system,
                 "preparation-receipt.json": encode({"summary": summary, "waves": receipts})}
        require(total_bytes + sum(map(len, files.values())) <= OUTPUT_LIMIT and provenance_bytes <= PROVENANCE_LIMIT,
                "Virtual Bank library exceeds its byte budget")
        for name, contents in files.items():
            write_output(name, contents)
        verify_inputs()
        require(time.monotonic() - started < PREPARATION_SECONDS, "Virtual Bank preparation exceeded its time budget")
        if stage is not None:
            reserve(stage, args.minimum_free_bytes, 0)
            if working is not None:
                reserve(working, args.minimum_free_bytes, 0)
            V1["publish"](stage, destination, working, provenance)
        return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("projection", type=Path)
    parser.add_argument("source", type=Path, help="Folder containing the exact Virtual Bank owner inputs")
    parser.add_argument("destination", type=Path, nargs="?")
    parser.add_argument("--projection-sha256", type=hex_argument, required=True)
    parser.add_argument("--map", type=Path, default=MAP)
    parser.add_argument("--map-sha256", type=hex_argument, required=True)
    parser.add_argument("--controls-sha256", type=hex_argument)
    parser.add_argument("--vsc55", type=Path)
    parser.add_argument("--vsc88", type=Path)
    parser.add_argument("--vsc88pro", type=Path)
    parser.add_argument("--driver", type=Path)
    parser.add_argument("--audit-only", action="store_true")
    parser.add_argument("--mode", choices=MODES, default="residual")
    parser.add_argument("--fit", choices=FIT_CHOICES, default="0.999")
    parser.add_argument("--seed", type=int, default=917)
    parser.add_argument("--provenance-dir", type=Path)
    parser.add_argument("--minimum-free-bytes", type=int, default=0)
    warhol.add_arguments(parser)
    args = parser.parse_args()
    try:
        print(json.dumps(prepare(args), sort_keys=True, allow_nan=False))
    except subprocess.CalledProcessError as error:
        detail = error.stderr.decode("utf-8", "replace").strip()
        parser.exit(1, f"Virtual Bank projector failed ({error.returncode}): {detail}\n")
    except (OSError, ValueError, RuntimeError, KeyError, TypeError) as error:
        parser.exit(1, f"Virtual Bank preparation failed: {error}\n")


if __name__ == "__main__":
    main()
