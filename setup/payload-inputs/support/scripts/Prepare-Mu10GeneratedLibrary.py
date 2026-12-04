"""Prepare the admitted MU-10 Oboe in a private generated sample cache."""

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
PATCH_ID = "yamaha.mu10.experimental.msb000.pc068"
CONTROL_FILE = "mu10-controls.bin"
RATE = 44100
OUTPUT_BUDGET = 2 * 1024 * 1024
PROVENANCE_BUDGET = 2 * 1024 * 1024
SECONDS_BUDGET = 60
# First traversal includes the guard used on its last interpolation interval.
GEOMETRY = ((12, 61, 1038, 80), (62, 69, 505, 0), (70, 75, 447, 40),
            (76, 86, 335, 0), (87, 97, 3163, 0), (98, 107, 2601, 0))
FULL_GEOMETRY = ((0, 61, 1038, 80), *GEOMETRY[1:5], (98, 111, 2601, 0), (112, 127, 442, 0))


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read_projection(raw):
    if len(raw) > OUTPUT_BUDGET:
        raise ValueError("MU-10 reference stream exceeded its budget")
    stream = io.BytesIO(raw)

    def take(source, size):
        data = source.read(size)
        if len(data) != size:
            raise ValueError("Truncated MU-10 projection stream")
        return data

    def words(source, count=1, word="I"):
        return struct.unpack("<" + str(count) + word, take(source, 4 * count))

    magic = take(stream, 8)
    if magic not in (b"QNMU1001", b"QNMU1002"):
        raise ValueError("Unrecognized MU-10 projection stream")
    geometry_by_zone = FULL_GEOMETRY if magic == b"QNMU1002" else GEOMETRY
    control_magic = b"QNMU10C2" if magic == b"QNMU1002" else b"QNMU10C1"
    control_size, = words(stream)
    keys = sum(high - low + 1 for low, high, _, _ in geometry_by_zone)
    if control_size != 12 + len(geometry_by_zone) * 17 * 4 + keys * 12:
        raise ValueError("Unexpected MU-10 control record size")
    controls = take(stream, control_size)
    source = io.BytesIO(controls)
    if take(source, 8) != control_magic or words(source) != (len(geometry_by_zone),):
        raise ValueError("Unrecognized MU-10 control projection")

    zones = []
    for expected in geometry_by_zone:
        geometry = words(source, 17)
        low, high, frames, carried, start, end, adjustment, filt, envelope, *registers = geometry
        if ((low, high, frames, carried) != expected or not 0 <= start < end == frames - 1
                or (carried and carried != end - start) or adjustment != (0x600 if low == 98 else 0)
                or filt != 1 or envelope != 1 or any(value > 255 for value in registers)):
            raise ValueError("MU-10 projection differs from the admitted Oboe geometry")
        key_count = high - low + 1
        pitch = words(source, key_count)
        qk = words(source, key_count, "i")
        glo = words(source, key_count, "i")
        if not all(pitch) or any(not -32768 <= value <= 32767 for value in qk) or any(
                not -128 <= value <= 127 for value in glo):
            raise ValueError("Invalid projected MU-10 key controls")

        first_bytes = take(stream, 4 * frames)
        carried_bytes = take(stream, 4 * carried)
        reference = np.frombuffer(first_bytes + carried_bytes, dtype="<f4").astype(np.float64)
        if (not np.isfinite(reference).all() or not np.any(reference)
                or reference.min() < -1 or reference.max() > 32767 / 32768):
            raise ValueError("Invalid MU-10 native reference samples")
        zones.append({
            "id": f"mu10-oboe-{low:03}", "keyLow": low, "keyHigh": high,
            # Playback uses the exact per-key pitch table in the control file.
            "rootKey": low + min(range(key_count), key=lambda index: abs(pitch[index] - 32768)),
            "firstFrames": frames, "carriedFrames": carried,
            "loop": {"start": start, "end": end}, "loopAdjustmentQ15": adjustment,
            "referenceFirstSha256": sha(first_bytes),
            "referenceCarriedSha256": sha(carried_bytes) if carried else None,
            "reference": reference,
        })
    if source.read(1) or stream.read(1):
        raise ValueError("Unexpected trailing MU-10 projection data")
    return controls, zones


def fit_zone(zone, target, rng, mode, check_phase, recipe=None):
    reference = zone["reference"]
    start, end = zone["loop"]["start"], zone["loop"]["end"]
    frames = zone["firstFrames"]
    if zone["carriedFrames"]:
        # Use one normalization across first and carried PCM. Guard the actual
        # join, then the carried loop's own wrap, without folding into the first run.
        bounds = None
        edges = ((end, frames), (len(reference) - 1, frames))
    else:
        bounds = (start, end)
        edges = ((end, start),)
        if zone["loopAdjustmentQ15"]:
            # The fractional wrap lands on the first interpolation interval.
            edges += ((start, start + 1),)
    cuts = (start, end + 1, frames)
    solve = warhol.fitter(fit.fit_wave, recipe, split_frames=cuts)
    fitted = solve(reference, RATE, bounds, target, rng, mode, check_phase, seam_edges=edges)
    seams = []
    for first, second in edges:
        original = float(reference[second] - reference[first])
        exported = float(fitted.output[second]) - float(fitted.output[first])
        expected = original * fitted.metrics["rmsGain"] if mode == "approximation" else 0.
        if abs(exported - expected) > 2e-6:
            raise RuntimeError("MU-10 export did not preserve a fitted loop edge")
        seams.append({"fromFrame": first, "toFrame": second, "referenceDelta": original, "exportDelta": exported})
    return fitted, seams


def prepare(args):
    recipe = warhol.recipe_from_args(args)
    probe = args.projection.resolve(strict=True)
    source = args.source.resolve(strict=True)
    roster = json.loads((HERE.parent / "config/owner-media-inputs-v1.json").read_bytes())
    entries = [entry for entry in roster["files"] if entry["family"] == "Experimental Oboe"]
    if (roster["schema"] != 1 or len(entries) != 2
            or {entry["filename"] for entry in entries} != {"xs289a0.ic07", "xr709a0.ic11"}):
        raise ValueError("Missing pinned MU-10 source identities")
    for entry in entries:
        path = source / entry["filename"]
        if path.stat().st_size != entry["bytes"] or sha(path.read_bytes()) != entry["sha256"]:
            raise ValueError(f'Incorrect MU-10 source identity: {entry["filename"]}')
    result = subprocess.run([str(probe), "--project-mu10", str(source)],
                            capture_output=True, timeout=30, check=True)
    controls, zones = read_projection(result.stdout)
    control_hash = sha(controls)
    settings = {
        "family": "mu10-experimental-oboe-v0.05", "mode": args.mode, "fit": args.fit,
        "seed": args.seed, "phasePass": not args.skip_phase, "workingRateFactor": fit.FACTOR,
        "retainWorkingPcm": args.provenance_dir is not None, "numpy": np.__version__,
        "sourceSha256": {entry["filename"]: entry["sha256"] for entry in entries},
        "tools": {part.name: warhol.tool_digest(part, recipe) for part in
                  (Path(__file__), Path(fit.__file__), HERE / "Prepare-Gm98GeneratedLibrary.py", probe)},
    }
    if controls.startswith(b"QNMU10C2"):
        settings["oboeControlMapVersion"] = 2
    if recipe is not None:
        settings["audioWarhol"] = recipe
    if args.audit_only:
        return {"settings": settings, "controlsSha256": control_hash,
                "zones": [{key: value for key, value in zone.items() if key != "reference"} for zone in zones]}

    destination = args.destination.resolve()
    provenance = args.provenance_dir.resolve() if args.provenance_dir is not None else None
    if destination.exists():
        raise ValueError("Choose a new MU-10 cache folder")
    if provenance is not None and (provenance.exists() or provenance.is_relative_to(destination)
                                   or destination.is_relative_to(provenance)):
        raise ValueError("Choose a fresh provenance directory outside the MU-10 cache")
    destination.parent.mkdir(parents=True, exist_ok=True)
    budget = OUTPUT_BUDGET
    if provenance is not None:
        budget += PROVENANCE_BUDGET
        provenance.parent.mkdir(parents=True, exist_ok=True)
        if shutil.disk_usage(provenance.parent).free < args.minimum_free_bytes + PROVENANCE_BUDGET:
            raise OSError("Insufficient free space for MU-10 provenance")
    if shutil.disk_usage(destination.parent).free < args.minimum_free_bytes + budget:
        raise OSError("Insufficient free space for the MU-10 library")

    stage = Path(tempfile.mkdtemp(prefix=destination.name + ".incoming-", dir=destination.parent))
    (stage / "audio").mkdir()
    ledger, patch_zones, waves = [], [], []
    working = None
    started = time.monotonic()

    def wave_file(asset_id, output):
        path = "audio/" + asset_id + ".wav"
        encoded = GM_FILES["float_wave"](output, RATE)
        (stage / path).write_bytes(encoded)
        ledger.append({"id": asset_id, "path": path, "sha256": sha(encoded)})
        if recipe is not None:
            return {"id": asset_id, **warhol.wave_receipt(output, encoded)}
        return None

    try:
        if provenance is not None:
            working = Path(tempfile.mkdtemp(prefix=provenance.name + ".incoming-", dir=provenance.parent))
        for index, zone in enumerate(zones):
            if time.monotonic() - started > SECONDS_BUDGET:
                raise RuntimeError("MU-10 preparation exceeded its runtime budget")
            asset_id = zone["id"]
            rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence([args.seed, index])))
            try:
                fitted, seams = fit_zone(zone, args.fit, rng, args.mode, not args.skip_phase, recipe)
            except RuntimeError as error:
                raise RuntimeError(f"{asset_id}: {error}") from error
            frames = zone["firstFrames"]
            first_receipt = wave_file(asset_id, fitted.output[:frames])
            patch_zone = {"asset": asset_id, "keyLow": zone["keyLow"], "keyHigh": zone["keyHigh"],
                          "velocityLow": 1, "velocityHigh": 127, "rootKey": zone["rootKey"],
                          "tuneCents": 0, "loop": zone["loop"]}
            if zone["carriedFrames"]:
                carried_id = asset_id + "-carried"
                carried_receipt = wave_file(carried_id, fitted.output[frames:])
                patch_zone["carriedAsset"] = carried_id
            patch_zones.append(patch_zone)
            record = {key: value for key, value in zone.items() if key != "reference"}
            record.update(fitted.metrics, seamEdges=seams)
            if recipe is not None:
                record["outputs"] = [first_receipt]
                if zone["carriedFrames"]:
                    record["outputs"].append(carried_receipt)
            if working is not None:
                saved = working / (asset_id + ".npy")
                np.save(saved, fitted.generated.astype("<f8"), allow_pickle=False)
                record["workingPcm"] = {"file": saved.name, "sha256": sha(saved.read_bytes()),
                                        "sampleRate": RATE * fit.FACTOR, "firstFrames": frames * fit.FACTOR}
            waves.append(record)

        (stage / CONTROL_FILE).write_bytes(controls)
        metadata = GM_FILES["json_bytes"]({"schema": 1, "patches": [{"id": PATCH_ID, "zones": patch_zones}]})
        (stage / "patch-metadata.json").write_bytes(metadata)
        ledger_bytes = GM_FILES["json_bytes"]({
            "schema": 1, "patchesSha256": sha(metadata), "mu10ControlsSha256": control_hash, "assets": ledger,
        })
        (stage / "sample-ledger.json").write_bytes(ledger_bytes)
        summary = {
            "waves": len(ledger), "patches": 1, "zones": len(zones),
            "firstFrames": sum(zone["firstFrames"] for zone in zones),
            "carriedFrames": sum(zone["carriedFrames"] for zone in zones),
            "minimumFit": min(wave["fit"] for wave in waves),
            "aboveUnitySamples": sum(wave["clipSamples"] for wave in waves),
            "maximumRmsDifference": max(abs(wave["referenceRms"] - wave["exportRms"]) for wave in waves),
            "controlsSha256": control_hash, "patchesSha256": sha(metadata), "ledgerSha256": sha(ledger_bytes),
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
    parser.add_argument("projection", type=Path, help="Built QnD native cache projection tool")
    parser.add_argument("source", type=Path, help="Folder with the exact MU-10 control and wave ROM pair")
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
        parser.exit(1, f"MU-10 projection failed ({error.returncode}): {message}\n")
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"{error}\n")
