"""Prepare existing SCVA findings without captures, rendering or compilation.

Read retained stereo-f32 captures in place. Write only small analysis and hash
receipts to a new directory in the registered QnD output root. No audio copy.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import math
from pathlib import Path
import re
import struct

SOURCE_SHA = "117e6aa147a96fbde5e10d2caf16c89965acc1e44235fd245992216cc620bdb1"
TONES = [0, 20, 39, 55, 139, 390, 551, 646, 948]
RECEIPTS = [
    "scva-cc1-voice-consumer-20261030/cc1-sample-rate-phase-correction-20261031.json",
    "scva-cc1-unqualified-strings-20261031/coverage-receipt.json",
    "scva-cc1-tone-stratified-20261031/flute-note60-coverage-receipt.json",
    "scva-cc1-tone-rate-stress-20261031/tone948-coverage-receipt.json",
    "scva-cc1-jp8-key-zone-scout-20261031/jp8-root61-receipt.json",
    "scva-cc1-jp8-key-zone-scout-20261031/tone55-root70-discriminator/jp8-root70-receipt.json",
    "scva-cc1-jp8-key-zone-scout-20261031/tone55-root82-discriminator/jp8-root82-receipt.json",
    "scva-cc1-muted-root-endpoint-screen-20261031/receipt.json",
]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def helper_module(path):
    spec = importlib.util.spec_from_file_location("scva_retained_analysis", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def phase_difference(a, b):
    return math.remainder(a - b, 2 * math.pi)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-root", type=Path, required=True)
    parser.add_argument("--sccore-dll", type=Path, required=True)
    parser.add_argument("--output-directory", type=Path, required=True)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    root = args.evidence_root.resolve()
    out = args.output_directory.resolve()
    require(out.parent == root, "Output must be directly under the QnD evidence root")
    require(not out.exists(), "Preserve existing intake receipts; select a new output directory")
    image = args.sccore_dll.read_bytes()
    require(hashlib.sha256(image).hexdigest() == SOURCE_SHA, "Wrong SCCore reference identity")

    def raw_tone(mapping, bank, program):
        first = image[0x19F1E30 + mapping]
        require(first != 0xFF, "Missing source map")
        second = image[0x19F18B0 + first * 128 + bank]
        require(second != 0xFF, "Missing source bank")
        return struct.unpack_from("<H", image, 0x19F22B0 + (second * 128 + program) * 2)[0]

    identities = []
    for name, bank, program, expected in [
        ("Strings", 0, 48, 390), ("Flute", 0, 73, 646),
        ("50's Sci-Fi", 2, 101, 948), ("JP8 Clav. 1", 33, 7, 55),
    ]:
        raw = raw_tone(3, bank, program)
        resolved = raw
        if 0x6000 <= raw < 0x8000:
            offset = 0x1896690 + (raw - 0x6000) * 24
            mapping, primary_bank, primary_program = image[offset + 16:offset + 19]
            resolved = raw_tone(mapping, primary_bank, primary_program) & 0x7FFF
        require(resolved == expected, name + " exact source identity changed")
        identities.append(dict(name=name, map=3, bank=bank, program=program,
                               raw_selector=raw, resolved_tone=resolved))

    header = (repo / "src/ScvaMapping.h").read_text(encoding="utf-8")
    body = header.split("constexpr bool scvaCc1ToneQualified", 1)[1].split("double scvaCc1Lfo1RateHz", 1)[0]
    require(sorted(map(int, re.findall(r"case (\d+)U:", body))) == TONES,
            "Runtime CC1 admission extends beyond the prepared tone families")
    packets = []
    for relative in RECEIPTS:
        path = root / relative
        data = json.loads(path.read_text(encoding="utf-8"))
        require(SOURCE_SHA in json.dumps(data), "Packet does not identify the pinned reference: " + relative)
        packets.append(dict(path=relative, sha256=sha(path), bytes=path.stat().st_size))

    helpers = helper_module(repo / "scripts/Analyze-ScvaCc1KeyZones.py")
    zones = helper_module(repo / "scripts/Analyze-ScvaCc1SourceZoneMap.py")
    root76 = root / "scva-cc1-jp8-key-zone-scout-20261031/tone55-root76-discriminator"
    inputs = {}

    def track(folder, note, wheel, product=False, center=None):
        prefix = "product-jp8clav" if product else "jp8clav"
        path = root76 / folder / f"{prefix}-note{note}-cc{wheel}.f32"
        require(path.stat().st_size == 768000, "Unexpected retained capture extent")
        signal, digest = helpers.load_capture(path.parent, note, wheel, prefix)
        inputs[str(path.relative_to(root))] = digest
        if product:
            sidecar = path.with_suffix(".state.json")
            state = json.loads(sidecar.read_text())
            require(state["source_sha256"] == SOURCE_SHA and
                    state["patch"]["tone_index"] == 55 and
                    state["patch"]["sample_wave_root_key"] == 76 and
                    state["patch"]["velocity"] == 100 and
                    state["patch"]["sample_rate"] == 48000 and
                    state["patch"]["note"] == note and state["patch"]["cc1"] == wheel,
                    "Retained product capture identity mismatch")
            inputs[str(sidecar.relative_to(root))] = sha(sidecar)
        center = center or helpers.fundamental_center(signal, note, 48000)
        return helpers.coherent_pitch_track(signal, center, 48000, 360), center

    wheels = [8, 16, 24, 32, 40, 48, 56, 64, 96, 104, 112, 120, 124, 126, 127]
    source_base, center = track("source-screen", 76, 0)
    product_base, _ = track("product-corrected-full", 76, 0, True, center)
    pairs = []
    for wheel in wheels:
        source_folder = "source-screen" if wheel in [8, 16, 24, 32, 64, 96, 127] else "source-refinement"
        source, _ = track(source_folder, 76, wheel, center=center)
        product, _ = track("product-corrected-full", 76, wheel, True, center)
        measured = helpers.fit_coherent_cc1(source_base, source)
        prepared = helpers.fit_coherent_cc1(product_base, product)
        depth_error = prepared[0] - measured[0]
        phase_error = phase_difference(prepared[1], measured[1])
        require(abs(depth_error) <= .50 and abs(phase_error) <= .010 and
                min(measured[2], prepared[2]) >= .80, "Root-76 retained comparison failed")
        pairs.append(dict(wheel=wheel, source_cents=measured[0], product_cents=prepared[0],
                          depth_error_cents=depth_error, phase_error_radians=phase_error,
                          source_r_squared=measured[2], product_r_squared=prepared[2]))

    repeats = []
    for wheel in [0, 48, 56, 127]:
        folder = "source-screen" if wheel in [0, 127] else "source-refinement"
        original = root76 / folder / f"jp8clav-note76-cc{wheel}.f32"
        repeated = root76 / (folder + "-repeat") / original.name
        product = root76 / "product-corrected-full" / f"product-jp8clav-note76-cc{wheel}.f32"
        product_repeat = root76 / "product-corrected-repeat" / product.name
        require(sha(original) == sha(repeated) and sha(product) == sha(product_repeat), "Repeat differs")
        for path in [original, repeated, product, product_repeat]:
            inputs[str(path.relative_to(root))] = sha(path)
        repeats.append(wheel)

    control_base, control_center = track("source-control78", 78, 0)
    control_product_base, _ = track("product-control78-current", 78, 0, True, control_center)
    controls = []
    for wheel in [64, 96, 127]:
        source, _ = track("source-control78", 78, wheel, center=control_center)
        product, _ = track("product-control78-current", 78, wheel, True, control_center)
        measured = helpers.fit_coherent_cc1(control_base, source)
        prepared = helpers.fit_coherent_cc1(control_product_base, product)
        require(abs(prepared[0] - measured[0]) <= .50 and min(measured[2], prepared[2]) >= .80,
                "Same-zone note-78 depth comparison failed")
        previous = root76 / "product-control78" / f"product-jp8clav-note78-cc{wheel}.f32"
        current = root76 / "product-control78-current" / previous.name
        require(sha(previous) == sha(current), "Root-76 transfer changed transposed note 78")
        inputs[str(previous.relative_to(root))] = sha(previous)
        controls.append(dict(note=78, wheel=wheel, depth_error_cents=prepared[0] - measured[0],
                             phase_error_radians=phase_difference(prepared[1], measured[1]),
                             product_unchanged=True))

    zone_map = zones.resolve(image, 55, 76)
    require(len(zone_map) == 1 and zone_map[0]["wave_root_key"] == 76 and
            zone_map[0]["wave_descriptor_index"] == 312, "Root-76 zone changed")
    sources = ["src/ScvaMapping.cpp", "src/ScvaMapping.h", "scripts/Prepare-ScvaCc1Runtime.py",
               "tests/ScvaCc1Tests.cpp", "scripts/Analyze-ScvaCc1KeyZones.py",
               "scripts/Analyze-ScvaCc1SourceZoneMap.py", "scripts/Prepare-ScvaIntegrationIntake.py"]
    result = dict(schema="qnd.scva.existing-findings-intake.v1", date="2026-11-01",
                  baseline_product_version="0.4.31", native_execution=False, new_captures=0,
                  new_pcm=False, builds=0, hardware_parity=False,
                  qualification="bounded software-reference findings; next application verification pending",
                  source_sha256=SOURCE_SHA, eligible_tones=TONES, source_identities=identities,
                  reviewed_packets=packets, root76=dict(zone=zone_map, velocity=100, sample_rate=48000,
                  compared_wheels=pairs, repeat_wheels=repeats, transposed_controls=controls,
                  maximum_depth_error_cents=max(abs(p["depth_error_cents"]) for p in pairs),
                  maximum_phase_error_radians=max(abs(p["phase_error_radians"]) for p in pairs),
                  historical_product_binary_binding="not independently reconstructed in this preparation; current compiled-source and VST3 gates remain pending"),
                  input_sha256=inputs, prepared_source_sha256={p: sha(repo / p) for p in sources})
    payload = json.dumps(result, indent=2) + "\n"
    require(len(payload.encode()) < 2000000, "Intake receipt exceeds 2 MB budget")
    out.mkdir()
    (out / "receipt.json").write_text(payload, encoding="utf-8")
    print(json.dumps(dict(receipt=str(out / "receipt.json"), packets=len(packets),
                         root76_wheel_comparisons=len(pairs), controls=len(controls),
                         maximum_depth_error_cents=result["root76"]["maximum_depth_error_cents"],
                         maximum_phase_error_radians=result["root76"]["maximum_phase_error_radians"])))


if __name__ == "__main__":
    main()
