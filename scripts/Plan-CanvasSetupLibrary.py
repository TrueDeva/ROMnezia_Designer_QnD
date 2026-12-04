"""Compile a full Canvas preparation plan from the qualified setup roster."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import runpy
import struct
import sys


HERE = Path(__file__).resolve().parent
DEFAULT_ROSTER = HERE.parent / "config/canvas-full-factory-v2.json"
PLAN = runpy.run_path(str(HERE / "Plan-CanvasWaveFits.py"))
MAX_ROSTER_BYTES = 3 * 1024 * 1024
# Pin canonical JSON content so checkout line endings and formatting do not
# change the accepted roster. This covers the platform controls hashes too.
ROSTER_SHA256 = "1b91a877c26907762f5055dc3c931496dc5f60d5e2b4fb25a4edd5aee0e7b245"
COUNTS = {"patches": 2543, "descriptors": 5254, "waves": 3587, "sourcePoints": 27607663}
MAX_WAVE_FRAMES = 1_048_576
SHA256 = re.compile("[0-9a-f]{64}")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def encode_plan(plan):
    return PLAN["encode"](plan)


def verify_roster(roster):
    require(sha256(encode_plan(roster)).hexdigest() == ROSTER_SHA256,
            "Canvas setup roster differs from its qualified identity")
    require(roster["schema"] == 2 and roster["family"] == "canvas-full-v2" and roster["counts"] == COUNTS,
            "Unexpected Canvas setup roster schema or counts")


def load_roster(path=DEFAULT_ROSTER):
    with Path(path).open("rb") as stream:
        encoded = stream.read(MAX_ROSTER_BYTES + 1)
    require(len(encoded) <= MAX_ROSTER_BYTES, "Canvas setup roster exceeds its input budget")
    roster = json.loads(encoded)
    verify_roster(roster)
    owners = json.loads((HERE.parent / "config/owner-media-inputs-v1.json").read_bytes())
    placements = {entry["placement"]: entry["sha256"] for entry in owners["files"]}
    require(roster["ownerInputs"] == {name: placements[name] for name in PLAN["OWNER_INPUTS"]},
            "Canvas setup roster differs from the owner input manifest")
    return roster


def projection_pins(roster, platform):
    pins = roster["projectionPins"].get(platform)
    require(isinstance(pins, dict) and set(pins) == {"metadataSha256", "controlsSha256"}
            and all(SHA256.fullmatch(value) for value in pins.values()),
            f"Canvas projector is unqualified for {platform}")
    return dict(pins)


def fit_jobs(rows, recipe):
    jobs = []
    coordinates = set()
    previous = (-1, "")
    for waveform_sha, pcm_sha, frames, mode, loop_start, compact_descriptors in rows:
        require(SHA256.fullmatch(pcm_sha) and type(frames) is int and 2 <= frames <= MAX_WAVE_FRAMES
                and mode in PLAN["MODES"].values(), "Invalid Canvas setup waveform fields")
        looping = mode in ("forward", "ping-pong")
        require((type(loop_start) is int and 0 <= loop_start < frames) if looping else loop_start is None,
                "Invalid Canvas setup loop geometry")
        waveform = {
            "decodedPcmSha256": pcm_sha, "sampleRate": 32000, "frameCount": frames, "playbackMode": mode,
            "loopStart": loop_start, "loopEndInclusive": frames - 1 if looping else None,
            "initialPoint": 0, "endOverride": 0, "loopDeltaSum": 0, "absolutePcm": False,
        }
        require(sha256(encode_plan(waveform)).hexdigest() == waveform_sha,
                "Canvas setup waveform identity differs from its geometry")

        descriptors = []
        for pool, index, root, scale in compact_descriptors:
            coordinate = (pool, index)
            require(0 <= pool < len(PLAN["POOLS"]) and 0 <= index < 5602 and 0 <= root <= 127
                    and scale == (922746880 if PLAN["POOLS"][pool] == "sc88" else 838860800)
                    and coordinate not in coordinates, "Invalid or duplicate Canvas setup descriptor")
            coordinates.add(coordinate)
            descriptors.append({"pool": PLAN["POOLS"][pool], "index": index,
                                "rootKey": root, "predictorScaleBits": scale})
        pools = {descriptor["pool"] for descriptor in descriptors}
        require(bool(pools), "Canvas setup waveform has no native descriptors")
        shared = "sc88" in pools and len(pools) > 1
        priority = 0 if shared else 2 if pools == {"sc88"} else 1
        order = (priority, waveform_sha)
        require(order > previous, "Canvas setup waveform order differs from the fit schedule")
        previous = order

        fit_hash = sha256(encode_plan({"waveform": waveform_sha, "recipe": recipe})).digest()
        jobs.append({"waveformSha256": waveform_sha, "fitJobSha256": fit_hash.hex(),
                     "seedWords": list(struct.unpack("<8I", fit_hash)), "waveform": waveform,
                     "descriptors": descriptors, "sharedAcrossScvaAndSc88": shared, "fitterBlocker": None})
    return jobs


def build_plan(roster, fit="0.999", seed=917, check_phase=True, exports=("residual",), *, projection_platform=None):
    """Return a qualified plan for the requested settings and current numeric runtime."""
    verify_roster(roster)
    if projection_platform is not None:
        projection_pins(roster, projection_platform)
    exports = tuple(exports)
    require(fit in PLAN["DECIMAL_FITS"] and type(seed) is int and 0 <= seed < 2 ** 32
            and type(check_phase) is bool and bool(exports) and len(set(exports)) == len(exports)
            and set(exports) <= set(PLAN["EXPORTS"]), "Invalid Canvas setup fit settings")
    recipe = PLAN["recipe_settings"](fit, seed, check_phase, 2)
    jobs = fit_jobs(roster["waveforms"], recipe)
    summary = PLAN["summarize"](jobs)
    coverage = roster["catalogueCoverage"]
    require(summary["distinctWaveforms"] == COUNTS["waves"] and summary["decodedDescriptors"] == COUNTS["descriptors"]
            and sum(job["waveform"]["frameCount"] for job in jobs) == COUNTS["sourcePoints"]
            and coverage["patches"] == COUNTS["patches"], "Canvas setup plan differs from the qualified extent")
    return {
        "schema": 1, "censusSha256": roster["censusSha256"], "ownerInputs": dict(roster["ownerInputs"]),
        "catalogueCoverage": dict(coverage), "recipe": recipe,
        "exports": [mode for mode in PLAN["EXPORTS"] if mode in exports], "summary": summary, "jobs": jobs,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--roster", type=Path, default=DEFAULT_ROSTER)
    parser.add_argument("--fit", choices=PLAN["DECIMAL_FITS"], default="0.999")
    parser.add_argument("--seed", type=int, default=917)
    parser.add_argument("--skip-phase", action="store_true")
    parser.add_argument("--export", action="append", choices=PLAN["EXPORTS"])
    parser.add_argument("--projection-platform")
    parser.add_argument("--output", type=Path, help="New plan file. Defaults to standard output.")
    args = parser.parse_args()
    plan = build_plan(load_roster(args.roster), args.fit, args.seed, not args.skip_phase,
                      args.export or ("residual",), projection_platform=args.projection_platform)
    encoded = encode_plan(plan)
    if args.output is None:
        sys.stdout.buffer.write(encoded)
    else:
        PLAN["publish"](args.output, encoded)


if __name__ == "__main__":
    main()
