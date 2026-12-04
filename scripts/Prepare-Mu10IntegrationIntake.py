"""Audit retained MU-10 evidence and extract compact TVA regression vectors.

No compiler, emulator, hardware, renderer or audio generation is invoked.
Owner research and the existing QnD runtime capsule are read-only inputs.
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
from pathlib import Path
import re

FIELDS = ("sample_counter", "mode_before", "level_before", "attack_speed",
          "attack_level", "decay_speed", "decay_level", "step_return",
          "mode_after", "level_after", "active_after")
FNV_OFFSET = 14695981039346656037
FNV_PRIME = 1099511628211


def require(value, message):
    if not value:
        raise ValueError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def checked_json(path, digest):
    require(sha(path) == digest, "Changed evidence: " + path.name)
    return json.loads(path.read_text(encoding="utf-8"))


def digest_word(digest, word):
    for shift in range(0, 32, 8):
        digest = ((digest ^ ((word >> shift) & 255)) * FNV_PRIME) & ((1 << 64) - 1)
    return digest


def retained_rows(path, first, last):
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            if row.get("channel", "0") != "0":
                continue
            counter = int(row["sample_counter"])
            if first <= counter <= last:
                yield tuple(int(row[field]) for field in FIELDS)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--owner-source", type=Path, required=True)
    parser.add_argument("--romnezia-root", type=Path, required=True)
    parser.add_argument("--output-directory", type=Path, required=True)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    owner = args.owner_source.resolve()
    root = args.romnezia_root.resolve()
    out = args.output_directory.resolve()
    require(out.parent == root / "90_Outputs/02_Designer_QnD",
            "Output must be under the registered QnD output root")
    require(not out.exists(), "Preserve prior intake receipts; select a new directory")
    experimental = repo / "runtime/mu10-inputs-v0.3.13/engine/backends/mu10/experimental"
    lock_path = repo / "config/mu10-oboe-backend-lock-v6.json"
    lock = json.loads(lock_path.read_text())
    for item in lock["artifacts"]:
        path = experimental / item["path"]
        require(path.is_file() and path.stat().st_size == item["bytes"] and
                sha(path) == item["sha256"], "Changed locked capsule: " + item["path"])
    closure_path = owner / "research/manifests/runs/yamaha-mu10-oboe-tva-mame-behavior-closure-v1.json"
    closure = checked_json(closure_path,
        "42c07a5f4c9982e11d4e5e316eafda1df011247785b0ebdf211f0818b1ffc5ae")
    for item in closure["evidence"]:
        path = owner / item["path"]
        require(path.stat().st_size == item["bytes"] and sha(path) == item["sha256"],
                "Changed closure input: " + item["path"])
    manifest_path = owner / "research/manifests/runs/yamaha-mu10-oboe-tva-contract-and-render-v15.json"
    manifest = checked_json(manifest_path,
        "61e8d2c18caa9928de557ec516a66b7daff2ef4b2cbeee3ca278fd2d4c72c23b")
    for name, field in [("src/mu10_experimental_envelope.c", "implementation_sha256"),
                        ("include/mu10_experimental_envelope.h", "header_sha256")]:
        require(sha(experimental / name) == manifest["c11_identity"][field],
                "Bundled envelope differs from the captured C11 model")

    artifact_pins = {item["path"]: item for item in manifest["artifacts"]}
    cases = []
    all_input_pins = {}
    sentinel = object()
    for case in manifest["cases"]:
        key = case["midi_key"]
        relative = f"90_Outputs/product/mame-tva-step-trace-v1/runs/key{key:03d}"
        first, last = case["first_attack_step"], case["retirement_sample_counter"]
        paths = [root / relative / name for name in ["swp00-tva.csv", "c11-envelope.csv"]]
        for path in paths:
            pin = artifact_pins[str(path.relative_to(root)).replace("\\", "/")]
            require(path.stat().st_size == pin["size_bytes"] and sha(path) == pin["sha256"],
                    "Changed retained state trace")
            all_input_pins[str(path.relative_to(root))] = pin["sha256"]
        original = iter(retained_rows(paths[0], first, last))
        candidate = iter(retained_rows(paths[1], first, last))
        digest = FNV_OFFSET
        count = 0
        while True:
            actual = next(original, sentinel)
            expected = next(candidate, sentinel)
            if actual is sentinel or expected is sentinel:
                require(actual is sentinel and expected is sentinel, "State trace row-count mismatch")
                break
            require(actual == expected and actual[0] == first + count,
                    "Retained native-model/C11 state mismatch")
            for word in actual:
                digest = digest_word(digest, word)
            count += 1
        require(count == case["compared_rows"] == last - first + 1,
                "State trace coverage mismatch")
        cases.append(dict(key=key, first=first, decay_update=case["decay_update"]["sample_counter"],
                          note_off=case["note_off"]["sample_counter"],
                          service=case["service_rewrite"]["sample_counter"],
                          terminal=last, rows=count, fnv1a64_le_u32=f"{digest:016x}"))
    require(sum(c["rows"] for c in cases) == 213854, "Incomplete four-case evidence")

    # The unfinished upstream packet has usable pre-instruction observations.
    # Do not misread the LOAD marker's old R0 as the result of the next load.
    producer_path = root / ("90_Outputs/product/mu10-oboe-glo-noteon-r0-producer-20261031-run3/"
                            "glo-r0-producer-capture.json")
    producer = json.loads(producer_path.read_text())
    require(producer["scope"] == dict(bank=0, wire_program=68, key=68,
                                     velocities=[1, 32, 64, 96, 127]), "Wrong GLO producer scope")
    markers = producer["markers"]

    def values(line):
        return {key: int(value, 16) for key, value in
                re.findall(r"\b([A-Z][A-Z0-9]*)=([0-9A-F]+)\b", line)}

    glo_inputs = []
    for index, velocity in enumerate([1, 32, 64, 96, 127]):
        source = values(markers["GLO_R0_SOURCE"][index])
        adjusted = values(markers["GLO_R0_ADJUST"][index])
        caller = values(markers["GLO_R0_CALLER"][index])
        load = values(markers["GLO_R0_LOAD"][index])
        require(source["VEL"] == adjusted["VEL"] == caller["VEL"] == load["VEL"] == velocity and
                source["KEY"] == 68 and source["PTRBYTE"] == 0x62 and
                source["OBJ39"] == 0x66 and source["ADJ"] == 0 and
                adjusted["R6"] == caller["ARG"] == load["STACK1C"] == 0x64 and
                load["R0"] == velocity, "GLO producer observation differs")
        require((source["PTRBYTE"] * source["OBJ39"]) // 0x63 == adjusted["R6"],
                "GLO upstream arithmetic mismatch")
        glo_inputs.append(dict(velocity=velocity, argument=caller["ARG"],
                               pre_load_r0=load["R0"], stack_word=load["STACK1C"]))

    header = """// Retained MAME software-reference envelope observations, not hardware parity.
// Derived from the hash-pinned v15 packet; no media or implementation payload.
// FNV-1a is a regression checksum, not the evidence's SHA-256 identity.
#pragma once
#include <array>
#include <cstdint>
namespace mu10_tva_reference {
struct Case {
    std::uint32_t key, first, decayUpdate, noteOff, service, terminal, rows;
    std::uint64_t digest;
};
inline constexpr std::array<Case,4> cases{{
"""
    for case in cases:
        header += "    {" + ",".join(str(case[k]) + "U" for k in
                  ["key", "first", "decay_update", "note_off", "service", "terminal", "rows"])
        header += ",0x" + case["fnv1a64_le_u32"] + "ULL},\n"
    header += "}};\n} // namespace mu10_tva_reference\n"
    receipt = dict(schema="qnd.mu10.existing-findings-intake.v1", date="2026-11-01",
                   baseline_version="0.4.31", builds=0, new_captures=0, new_pcm=False,
                   capsule_lock_sha256=sha(lock_path), locked_artifacts_verified=len(lock["artifacts"]),
                   closure_manifest_sha256=sha(closure_path), closure_evidence_verified=len(closure["evidence"]),
                   v15_manifest_sha256=sha(manifest_path), total_matched_rows=213854,
                   cases=cases, input_pins=all_input_pins,
                   cpp_regression_execution="pending next requested build",
                   native_hardware_parity=False,
                   playable_key_range=[12, 107], tva_contiguous_evidence_key_range=[36, 96],
                   editable_tva_tvf_admitted=False,
                   glo_upstream=dict(receipt_sha256=sha(producer_path), sampled_inputs=glo_inputs,
                   boundary="LOAD marker is pre-instruction: stack word is 100, R0 still equals velocity; no post-load R0 observation claimed"),
                   generated_header_sha256=hashlib.sha256(header.encode()).hexdigest(),
                   prepared_script_sha256=sha(Path(__file__)))
    payload = json.dumps(receipt, indent=2) + "\n"
    require(len(payload.encode()) + len(header.encode()) < 1000000, "Preparation exceeds 1 MB budget")
    out.mkdir()
    (out / "OboeTva.h").write_text(header, encoding="utf-8", newline="\n")
    (out / "receipt.json").write_text(payload, encoding="utf-8", newline="\n")
    print(json.dumps(dict(receipt=str(out / "receipt.json"), capsule_files=len(lock["artifacts"]),
                         closure_files=len(closure["evidence"]), matched_rows=213854,
                         cases=cases, header_sha256=receipt["generated_header_sha256"])))


if __name__ == "__main__":
    main()
