"""Build the fixed-path QnD program installer using the pinned NSIS toolchain."""
from argparse import ArgumentParser
from hashlib import file_digest
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


SOURCE = Path(__file__).resolve().parent
PROJECT = SOURCE.parents[2]
NSIS_DIST_SHA256 = "db9a1038bbc0e53fef24f423fd609979bd578e942f1be1198db186d1c42652a3"
NSIS_FILES = {
    "makensis.exe": "4ec390d0f96f9728507fbc2f4e91311dd90bfc6c8ddfe2159357b3651ae151c0",
    "Stubs/zlib-x86-unicode": "577beebf93003432c0104641d8a7e49ca8366253eece062dd5bec8ad2ad87a09",
    "Stubs/uninst": "ba82bb5d90262417a18cec6631bbd8b880020eb159b45f264a9145196dfb8f3a",
    "Plugins/x86-unicode/System.dll": "afe032f942e2ed0bf7494ec08ba813f5739fb522c640bde81d30ecaf9f894432",
    "Plugins/x86-unicode/nsExec.dll": "1dee37f6abb2dec9e767bd022d29386b6b295bbd55bf316d2649b8d298f89e9d",
}


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", type=Path, required=True)
    parser.add_argument("--payload", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--version", required=True)
    args = parser.parse_args()
    compiler = args.compiler.resolve(strict=True)
    payload = args.payload.resolve(strict=True)
    output = args.output.resolve()
    if not re.fullmatch(r"[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}", args.version):
        parser.error("Expected an x.y.z program version.")
    for filename, expected in NSIS_FILES.items():
        if digest(compiler.parent / filename) != expected:
            raise ValueError(f"Unexpected NSIS 3.13 file: {filename}")
    nsis_version = subprocess.check_output([str(compiler), "/VERSION"], text=True, timeout=30).strip()
    if nsis_version != "v3.13":
        raise ValueError(f"Expected NSIS v3.13, got {nsis_version}.")
    programs = (
        "Standalone/ROMneziaDesignerQnD.exe",
        "VST3/ROMneziaDesignerQnD.vst3/Contents/x86_64-win/ROMneziaDesignerQnD.vst3",
        "VST3/ROMneziaDesignerQnD.vst3/Contents/Resources/moduleinfo.json",
    )
    payload_pins = {name: digest(payload / name) for name in programs}
    legacy = json.loads((SOURCE / "LegacyPackages.json").read_bytes())
    guid = r"\{[0-9A-F]{8}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{12}\}"
    if not re.fullmatch(guid, legacy["upgradeCode"]) or any(
        not re.fullmatch(guid, pin["productCode"])
        or not re.fullmatch(r"[0-9a-f]{64}", pin["sha256"])
        or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", pin["version"])
        for pin in legacy["packages"]
    ):
        raise ValueError("Invalid trusted legacy MSI package pins.")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="qnd-nsis-", dir=output.parent) as temp:
        stage = Path(temp)
        generated = stage / "LegacyPins.nsh"
        lines = [f'!define LEGACY_UPGRADE_CODE "{legacy["upgradeCode"]}"',
                 "!macro LegacyPins"]
        for pin in legacy["packages"]:
            lines.append(f'  !insertmacro LegacyPin "{pin["productCode"]}" "{pin["sha256"]}" "{pin["version"]}"')
        lines.append("!macroend")
        generated.write_text("\n".join(lines) + "\n", encoding="utf-8")
        candidate = stage / "ProgramWorker.exe"
        subprocess.run([
            str(compiler),
            "/INPUTCHARSET", "UTF8",
            "/WX",
            f"/DQND_OUT={candidate}",
            f"/DQND_VERSION={args.version}",
            f"/DQND_PAYLOAD={payload}",
            f"/DQND_LICENSES={PROJECT / 'docs/licenses'}",
            f"/DQND_AGPL={PROJECT / 'LICENSE'}",
            f"/DQND_LEGACY_PINS={generated}",
            str(SOURCE / "ProgramWorker.nsi"),
        ], check=True, timeout=180)
        os.replace(candidate, output)
    receipt = {
        "version": args.version,
        "engine": "NSIS",
        "engineVersion": "3.13",
        "compression": "zlib",
        "engineLicense": "zlib/libpng",
        "upstreamInstallerSha256": NSIS_DIST_SHA256,
        "engineFiles": NSIS_FILES,
        "sha256": digest(output),
        "bytes": output.stat().st_size,
        "programs": payload_pins,
        "legacyPackages": legacy,
    }
    output.with_suffix(".json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
