"""Plan shared SCVA and SC-88 waveform fits from the pinned native census."""

import argparse
from collections import Counter, defaultdict
import csv
from hashlib import file_digest, sha256
import io
import json
import os
from pathlib import Path
import platform
import re
import runpy
import struct
import tempfile


ROOT = Path(__file__).resolve().parents[1]
STANDARD_TOOL_DIGEST = runpy.run_path(str(ROOT / "scripts/AudioWarholPreparation.py"))["tool_digest"]
FIELDS = ("pool", "index", "frames", "pcmSha256", "mode", "loopStart", "initial",
          "endOverride", "loopDeltaSum", "absolutePcm", "predictorScaleBits", "root")
POOLS = ("scva_melodic", "scva_kit", "sc88")
MODES = {0: "forward", 16: "ping-pong", 128: "one-shot", 136: "reverse-one-shot"}
DECIMAL_FITS = ("0.9", "0.99", "0.999", "0.999999999")
EXPORTS = ("residual", "approximation")
OWNER_INPUTS = ("SC-88/v1.00/control.bin", "SC-88/v1.00/wave.bin", "Sound-Canvas-VA/v1.1.6-reference/SCCore.dll")
MAX_CENSUS_BYTES = 2 * 1024 * 1024
MAX_PLAN_BYTES = 8 * 1024 * 1024
CATALOGUE = ROOT / "src/BackendLibrary.cpp"


def encode(data):
    return (json.dumps(data, sort_keys=True, separators=(",", ":"), ensure_ascii=True) + "\n").encode("ascii")


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def read_census(census, qualification):
    if census.stat().st_size > MAX_CENSUS_BYTES:
        raise ValueError("The Canvas census exceeds its input budget")
    encoded = census.read_bytes()
    receipt = json.loads(qualification.read_bytes())
    census_sha = sha256(encoded).hexdigest()
    if receipt["waveHashesSha256"] != census_sha:
        raise ValueError("The Canvas census did not match its qualification receipt")
    roster = json.loads((ROOT / "config/owner-media-inputs-v1.json").read_bytes())
    owner_hashes = {record["placement"]: record["sha256"] for record in roster["files"]}
    expected = {name: owner_hashes[name] for name in OWNER_INPUTS}
    if receipt["ownerInputs"] != expected:
        raise ValueError("The SCVA or SC-88 inputs differ from the Setup roster")
    table = csv.DictReader(io.StringIO(encoded.decode("utf-8-sig"), newline=""))
    if tuple(table.fieldnames or ()) != FIELDS:
        raise ValueError("Unexpected Canvas census columns")
    rows = []
    for record in table:
        if (len(record) != len(FIELDS) or record["pool"] not in POOLS
                or not re.fullmatch(r"[0-9a-f]{64}", record["pcmSha256"] or "")):
            raise ValueError("Invalid Canvas waveform identity")
        row = {key: int(value) if key not in ("pool", "pcmSha256") else value
               for key, value in record.items()}
        if (row["mode"] not in MODES or row["frames"] < 1 or row["index"] < 0
                or row["absolutePcm"] not in (0, 1)
                or not 0 <= row["root"] <= 127 or not 0 <= row["predictorScaleBits"] < 2 ** 32):
            raise ValueError("Invalid Canvas waveform geometry")
        rows.append(row)
    totals = Counter(row["pool"] for row in rows)
    frames = Counter()
    for row in rows:
        frames[row["pool"]] += row["frames"]
    if (totals != {name: entry["waves"] for name, entry in receipt["pools"].items()}
            or frames != {name: entry["frames"] for name, entry in receipt["pools"].items()}):
        raise ValueError("The Canvas census roster differs from the native receipt")
    return rows, census_sha, expected


def waveform_identity(row):
    looping = row["mode"] in (0, 16)
    return {
        "decodedPcmSha256": row["pcmSha256"],
        "sampleRate": 32000,
        "frameCount": row["frames"],
        "playbackMode": MODES[row["mode"]],
        "loopStart": row["loopStart"] if looping else None,
        "loopEndInclusive": row["frames"] - 1 if looping else None,
        "initialPoint": row["initial"],
        "endOverride": row["endOverride"],
        "loopDeltaSum": row["loopDeltaSum"],
        "absolutePcm": bool(row["absolutePcm"]),
    }


def unsupported_geometry(identity, recipe_version=1):
    if recipe_version == 1 and identity["playbackMode"] == "reverse-one-shot":
        return "reverse one-shot"
    if identity["initialPoint"] != 0:
        return "nonzero initial point"
    if identity["endOverride"] or identity["loopDeltaSum"] or identity["absolutePcm"]:
        return "different continuation"
    end = identity["loopEndInclusive"]
    minimum_loop_width = 1 if recipe_version == 1 else 0
    if (identity["frameCount"] < 2
            or (end is not None and not 0 <= identity["loopStart"] <= end - minimum_loop_width)):
        return "point extent outside the current fitter"
    return None


def recipe_settings(fit, seed, phase, version=1):
    import numpy as np
    from numpy.core import _multiarray_umath

    settings = {
        "fit": fit, "seed": seed, "checkPhase": phase, "workingRateFactor": 4,
        "python": platform.python_version(), "numpy": np.__version__,
        "numericCoreSha256": digest(Path(_multiarray_umath.__file__)),
        "fitters": {name: STANDARD_TOOL_DIGEST(ROOT / "scripts" / name)
                    for name in ("CanvasNoiseFit.py", "Gm98NoiseFit.py")},
    }
    if version == 2:
        settings["recipeVersion"] = version
        settings["fitters"]["CanvasFullNoiseFit.py"] = STANDARD_TOOL_DIGEST(ROOT / "scripts/CanvasFullNoiseFit.py")
    return settings


def build_jobs(rows, recipe):
    recipe_version = recipe.get("recipeVersion", 1)
    grouped = defaultdict(list)
    coordinates = set()
    for row in rows:
        coordinate = (row["pool"], row["index"])
        if coordinate in coordinates:
            raise ValueError("Duplicate Canvas waveform coordinate")
        coordinates.add(coordinate)
        grouped[encode(waveform_identity(row))].append(row)

    jobs = []
    for canonical, members in grouped.items():
        identity = json.loads(canonical)
        waveform_id = sha256(canonical).hexdigest()
        fit_id = sha256(encode({"waveform": waveform_id, "recipe": recipe})).hexdigest()
        descriptors = [
            {"pool": row["pool"], "index": row["index"], "rootKey": row["root"],
             "predictorScaleBits": row["predictorScaleBits"]}
            for row in sorted(members, key=lambda row: (POOLS.index(row["pool"]), row["index"]))
        ]
        pools = {row["pool"] for row in members}
        shared = "sc88" in pools and len(pools) > 1
        priority = 0 if shared else (2 if pools == {"sc88"} else 1)
        jobs.append((priority, {
            "waveformSha256": waveform_id,
            "fitJobSha256": fit_id,
            "seedWords": struct.unpack("<8I", bytes.fromhex(fit_id)),
            "waveform": identity,
            "descriptors": descriptors,
            "sharedAcrossScvaAndSc88": shared,
            "fitterBlocker": unsupported_geometry(identity, recipe_version),
        }))
    return [job for _, job in sorted(jobs, key=lambda item: (item[0], item[1]["waveformSha256"]))]


def select_catalogue_rows(rows, census_sha, owner_hashes, routes, catalogue):
    receipt_bytes = (routes / "route-qualification.json").read_bytes()
    receipt = json.loads(receipt_bytes)
    if (receipt["status"] != "PASS" or not receipt["twoNativeRunsIdentical"]
            or not receipt["replayedWaveCsvByteIdentical"] or receipt["priorWaveCsvSha256"] != census_sha
            or receipt["ownerInputSha256"] != owner_hashes):
        raise ValueError("Canvas native routes do not match the qualified waveform census")

    source = catalogue.read_bytes()
    patch_ids = {}
    for line in source.decode("utf-8-sig").splitlines():
        raw = line.strip()
        if not raw.startswith(('"roland.scva.', '"roland.sc88.')):
            continue
        fields = raw[1:].rstrip('\",').split(r"\t")
        bank, profile, program = map(int, fields[4:7])
        key = (profile, program) if fields[7:8] == ["drum-kit"] else (profile, bank, program)
        if key in patch_ids:
            raise ValueError("Duplicate Canvas catalogue selector")
        patch_ids[key] = fields[0]
    if not patch_ids or len(set(patch_ids.values())) != len(patch_ids):
        raise ValueError("Missing or duplicate Canvas catalogue identities")

    def table(name):
        path = routes / name
        if path.stat().st_size > MAX_CENSUS_BYTES:
            raise ValueError(f"Canvas route table exceeds its size budget: {name}")
        data = path.read_bytes()
        if receipt["outputs"][name] != {"sha256": sha256(data).hexdigest(), "bytes": len(data)}:
            raise ValueError(f"Canvas route table differs from its qualification receipt: {name}")
        return csv.DictReader(io.StringIO(data.decode("utf-8-sig"), newline=""))

    available = {(row["pool"], row["index"]) for row in rows}
    if len(available) != len(rows):
        raise ValueError("Duplicate Canvas waveform coordinate")
    reachable = set()
    resolved = set()
    for selectors, bindings, index, columns, pools in (
        ("melodic-patches.csv", "melodic-key-ranges.csv", "patchIndex",
         ("map", "bankMsb", "programZeroBased"), ("sc88", "scva_melodic")),
        ("scva-kits.csv", "scva-kit-partial-routes.csv", "kitIndex",
         ("map", "programZeroBased"), ("scva_kit",)),
    ):
        native = {}
        for record in table(selectors):
            ordinal = int(record[index])
            if ordinal in native:
                raise ValueError(f"Duplicate Canvas native selector index: {selectors}")
            native[ordinal] = tuple(int(record[name]) for name in columns)
        if len(set(native.values())) != len(native):
            raise ValueError(f"Duplicate Canvas native selector: {selectors}")
        for record in table(bindings):
            if record["state"] != "routed":
                continue
            selector = native[int(record[index])]
            wave = (record["pool"], int(record["waveIndex"]))
            if wave not in available or wave[0] not in pools:
                raise ValueError(f"Canvas route refers to an unknown descriptor: {bindings}")
            if selector in patch_ids:
                resolved.add(selector)
                reachable.add(wave)

    if resolved != patch_ids.keys():
        missing = next(patch_ids[key] for key in patch_ids if key not in resolved)
        raise ValueError(f"Canvas catalogue address has no exact native waveform route: {missing}")
    return [row for row in rows if (row["pool"], row["index"]) in reachable], {
        "patches": len(patch_ids),
        "patchIdsSha256": sha256(encode(sorted(patch_ids.values()))).hexdigest(),
        "sourceSha256": sha256(source).hexdigest(),
        "routeQualificationSha256": sha256(receipt_bytes).hexdigest(),
    }


def summarize(jobs):
    ready = [job for job in jobs if job["fitterBlocker"] is None]
    return {
        "decodedDescriptors": sum(len(job["descriptors"]) for job in jobs),
        "distinctWaveforms": len(jobs),
        "sharedAcrossScvaAndSc88": sum(job["sharedAcrossScvaAndSc88"] for job in jobs),
        "fitReadyWaveforms": len(ready),
        "fitReadyDescriptors": sum(len(job["descriptors"]) for job in ready),
        "fitReadySharedAcrossScvaAndSc88": sum(job["sharedAcrossScvaAndSc88"] for job in ready),
        "blockedWaveformsByReason": dict(Counter(job["fitterBlocker"] for job in jobs if job["fitterBlocker"])),
        "float32BytesSavedForFitReadyDescriptors": sum(
            4 * job["waveform"]["frameCount"] * (len(job["descriptors"]) - 1) for job in ready
        ),
    }


def publish(path, content):
    if len(content) > MAX_PLAN_BYTES:
        raise ValueError("The Canvas fit plan exceeds its output budget")
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".canvas-fit-plan-", delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(content)
        os.link(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("census", type=Path)
    parser.add_argument("qualification", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--fit", choices=DECIMAL_FITS, default="0.999")
    parser.add_argument("--seed", type=int, default=917)
    parser.add_argument("--skip-phase", action="store_true")
    parser.add_argument("--export", action="append", choices=EXPORTS)
    parser.add_argument("--recipe-version", type=int, choices=(1, 2), default=1)
    parser.add_argument("--catalogue-routes", type=Path, help="Directory with the qualified native route evidence (v2)")
    parser.add_argument("--catalogue", type=Path, default=CATALOGUE, help="Exact catalogue source for --catalogue-routes")
    args = parser.parse_args()
    if not 0 <= args.seed < 2 ** 32:
        parser.error("Choose an unsigned 32-bit seed")
    if args.catalogue_routes is not None and args.recipe_version != 2:
        parser.error("--catalogue-routes requires --recipe-version 2")
    rows, census_sha, owner_hashes = read_census(args.census, args.qualification)
    coverage = None
    if args.catalogue_routes is not None:
        rows, coverage = select_catalogue_rows(rows, census_sha, owner_hashes, args.catalogue_routes, args.catalogue)
    recipe = recipe_settings(args.fit, args.seed, not args.skip_phase, args.recipe_version)
    exports = args.export or ["residual"]
    jobs = build_jobs(rows, recipe)
    summary = summarize(jobs)
    plan = {"schema": 1, "censusSha256": census_sha, "ownerInputs": owner_hashes, "recipe": recipe,
            "exports": [mode for mode in EXPORTS if mode in exports], "summary": summary, "jobs": jobs}
    if coverage is not None:
        plan["catalogueCoverage"] = coverage
    publish(args.output, encode(plan))
    print(json.dumps(summary, sort_keys=True))


if __name__ == "__main__":
    main()
