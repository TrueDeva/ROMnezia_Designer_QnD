"""Emit the qualified full Virtual Bank selectors and native waveform geometry."""

from argparse import ArgumentParser
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import re


FAMILY = "virtual-bank-full-v2"
PROFILES = ("sc55", "sc88", "sc88pro")
DESCRIPTOR_COUNTS = (605, 910, 1110)
REACHABLE_COUNTS = (563, 888, 1110)
ROUTES_BY_PROFILE = {
    (0, False): 350, (0, True): 10,
    (1, False): 542, (1, True): 15,
    (2, False): 902, (2, True): 26,
}
UNAVAILABLE = ["roland.vsc32.sc88.msb008.pc066", "roland.vsc32.sc88.msb009.pc040"]
HASH = re.compile(r"[0-9a-f]{64}")
MAX_MAP_BYTES = 1_048_576


def require(condition, message):
    if not condition:
        raise ValueError(message)


def encode(value):
    return (json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True) + "\n").encode("ascii")


def unique_object(pairs):
    obj = dict(pairs)
    require(len(obj) == len(pairs), "Duplicate field in the full Virtual Bank map.")
    return obj


def is_hash(value):
    return isinstance(value, str) and HASH.fullmatch(value) is not None


def is_integer(value, low, high):
    return type(value) is int and low <= value <= high


def validate_identity(map_data):
    owner_inputs = map_data["ownerInputs"]
    require(isinstance(owner_inputs, dict)
            and set(owner_inputs) == {"VSC.vxd", "vsc55.dat", "vsc88.dat", "vsc88pro.dat"}
            and all(is_hash(pin) for pin in owner_inputs.values()),
            "Invalid full Virtual Bank source identities.")
    recipe = map_data["fitRecipe"]
    settings = {
        "version": "virtual-full-native-v2", "rootSeed": 917, "workingRateFactor": 4,
        "phaseCheck": True, "python": "3.12.10", "numpy": "1.26.4",
    }
    require(isinstance(recipe, dict) and set(recipe) == {*settings, "commonCoreSha256", "fitterSha256"}
            and all(type(recipe[key]) is type(value) and recipe[key] == value for key, value in settings.items())
            and all(is_hash(recipe[key]) for key in ("commonCoreSha256", "fitterSha256")),
            "Invalid full Virtual Bank fitting recipe.")


def collect_waves(assets):
    require(isinstance(assets, list) and len(assets) == 1001, "Invalid full Virtual Bank waveform count.")
    waves, bindings, wave_ids = [], {}, set()
    for index, asset in enumerate(assets):
        require(isinstance(asset, dict) and set(asset) == {
            "frames", "loopLength", "loopMode", "guardDeltaSigned8", "sampleRate", "waveformSha256",
            "sourceSigned8Sha256", "sourceFloat32Sha256", "id", "descriptors",
        }, f"Invalid waveform record at index {index}.")
        frames, loop, mode, delta = (asset[key] for key in ("frames", "loopLength", "loopMode", "guardDeltaSigned8"))
        require(is_integer(frames, 2, 65535) and is_integer(loop, 1, frames - 1)
                and type(mode) is int and mode in (0, 2) and (mode == 0 or loop == 17)
                and is_integer(delta, -255 if mode == 0 else -127, 255 if mode == 0 else 128)
                and is_integer(asset["sampleRate"], 22_050, 22_050),
                f"Invalid full Virtual Bank waveform geometry at index {index}.")
        hashes = (asset["waveformSha256"], asset["sourceSigned8Sha256"], asset["sourceFloat32Sha256"])
        require(all(is_hash(value) for value in hashes), f"Invalid waveform identity at index {index}.")
        identity = {
            "frames": frames, "loopLength": loop, "loopMode": mode, "sampleRate": 22_050,
            "float32Sha256": hashes[2], "interpolationLaw": "d4e10-signed8-q15",
            "phaseLaw": "q15-subtract-loopdelta",
            "terminalLaw": "none" if mode == 0 else "control-tick-one-shot",
        }
        asset_id = asset["id"]
        require(sha256(encode(identity)).hexdigest() == hashes[0]
                and asset_id == f"vsc-wave-{hashes[0]}" and asset_id not in wave_ids,
                f"Repeated or inconsistent waveform identity at index {index}.")
        wave_ids.add(asset_id)
        descriptors = asset["descriptors"]
        require(isinstance(descriptors, list) and descriptors,
                f"Missing waveform descriptors at index {index}.")
        for pair in descriptors:
            require(isinstance(pair, list) and len(pair) == 2
                    and is_integer(pair[0], 0, len(PROFILES) - 1)
                    and is_integer(pair[1], 0, DESCRIPTOR_COUNTS[pair[0]] - 1),
                    f"Invalid descriptor in waveform at index {index}.")
            coordinate = tuple(pair)
            require(coordinate not in bindings, f"Repeated native waveform descriptor {coordinate}.")
            bindings[coordinate] = index
        require(descriptors == sorted(descriptors), f"Descriptors are out of order at index {index}.")
        waves.append((*descriptors[0], frames, loop, mode, delta))

    require(Counter(wave[4] for wave in waves) == {0: 840, 2: 161}
            and sum(wave[2] for wave in waves) == 3_507_893
            and Counter(wave[4] for wave in waves if wave[5] != 0) == {0: 152, 2: 15}
            and Counter(profile for profile, _ in bindings) == dict(enumerate(REACHABLE_COUNTS)),
            "Full Virtual Bank waveform coverage differs from the native census.")
    return waves, sorted((*coordinate, asset) for coordinate, asset in bindings.items())


def collect_routes(records):
    require(isinstance(records, list) and len(records) == 1845, "Invalid full Virtual Bank patch count.")
    ids, routes = [], []
    for record in records:
        require(isinstance(record, dict) and set(record) == {"id", "profile", "bank", "program", "kind"},
                "Invalid full Virtual Bank selector.")
        profile, bank, program, kind = (record[key] for key in ("profile", "bank", "program", "kind"))
        require(is_integer(profile, 0, len(PROFILES) - 1)
                and is_integer(bank, 0, 127) and is_integer(program, 0, 127)
                and kind in ("melodic", "kit") and (kind != "kit" or bank == 0),
                "Invalid full Virtual Bank selector.")
        kit = kind == "kit"
        family = "drums" if kit else f"msb{bank:03}"
        patch_id = f"roland.vsc32.{PROFILES[profile]}.{family}.pc{program + 1:03}"
        require(record["id"] == patch_id and patch_id not in UNAVAILABLE
                and (not ids or patch_id > ids[-1]), f"Invalid or repeated native selector {patch_id}.")
        ids.append(patch_id)
        routes.append((profile, bank, program, kit))
    require(Counter((profile, kit) for profile, _, _, kit in routes) == ROUTES_BY_PROFILE,
            "Full Virtual Bank patch coverage differs from the native census.")
    return ids, routes


def cpp_array(kind, name, rows):
    return [f"inline constexpr std::array<{kind}, {len(rows)}> {name} {{{{",
            *(f"    {row}," for row in rows), "}};"]


def cpp_row(unsigned, trailing=None):
    fields = [f"{value}U" for value in unsigned]
    if trailing is not None:
        fields.append(str(trailing))
    return "{ " + ", ".join(fields) + " }"


def write_changed(target, data):
    target.parent.mkdir(parents=True, exist_ok=True)
    if not target.exists() or target.read_bytes() != data:
        target.write_bytes(data)


def prepare(source, target, metadata_target=None):
    with source.open("rb") as stream:
        raw = stream.read(MAX_MAP_BYTES + 1)
    require(len(raw) <= MAX_MAP_BYTES, "Full Virtual Bank map exceeds its size bound.")
    map_data = json.loads(raw, object_pairs_hook=unique_object)
    require(isinstance(map_data, dict)
            and set(map_data) == {"schema", "family", "ownerInputs", "fitRecipe", "assets", "routes", "unavailable"}
            and is_integer(map_data["schema"], 2, 2) and map_data["family"] == FAMILY
            and map_data["unavailable"] == UNAVAILABLE, "Unsupported full Virtual Bank map.")
    validate_identity(map_data)
    waves, bindings = collect_waves(map_data["assets"])
    ids, routes = collect_routes(map_data["routes"])
    metadata = encode({
        "schema": 1, "vscWaves": [{"id": asset["id"], "frames": asset["frames"]} for asset in map_data["assets"]],
        "patches": map_data["routes"],
    })
    rows = [
        "#pragma once",
        "// Qualified Virtual Bank selectors and geometry. No owner media payload.",
        "#include <array>",
        "#include <string_view>",
        "",
        "namespace qnd::virtual_bank::full_detail {",
        "struct Wave { unsigned profile, sample, frames, loopLength, loopMode; int guardDeltaSigned8; };",
        "struct Binding { unsigned profile, sample, asset; };",
        "struct Route { unsigned profile, bank, program; bool kit; };",
        f'inline constexpr auto mapSha256 = "{sha256(raw).hexdigest()}";',
        f'inline constexpr auto metadataSha256 = "{sha256(metadata).hexdigest()}";',
        "",
        *cpp_array("Wave", "waves", [cpp_row(wave[:-1], wave[-1]) for wave in waves]),
        *cpp_array("Binding", "bindings", [cpp_row(binding) for binding in bindings]),
        *cpp_array("std::string_view", "ids", [json.dumps(patch_id) for patch_id in ids]),
        *cpp_array("Route", "routes", [cpp_row(route[:-1], "true" if route[-1] else "false") for route in routes]),
        "}",
        "",
    ]
    write_changed(target, "\n".join(rows).encode("ascii"))
    if metadata_target is not None:
        write_changed(metadata_target, metadata)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("target", type=Path)
    parser.add_argument("metadata_target", type=Path, nargs="?")
    args = parser.parse_args()
    prepare(args.source, args.target, args.metadata_target)
