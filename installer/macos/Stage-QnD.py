"""Stage a private arm64 standalone and its macOS setup support."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

from ValidateArtifacts import (APP_NAME, BUNDLE_ID, PROJECTOR_NAME, RECEIPT_NAME,
                               app_inventory, sha256, validate_projector)


ROOT = Path(__file__).resolve().parents[2]
SUPPORT_FILES = (
    "installer/SetupMedia.py",
    "installer/macos/Setup-QnD.py",
    "installer/macos/ValidateArtifacts.py",
    "scripts/Check-OwnerMedia.py",
    "scripts/Prepare-Gm98GeneratedLibrary.py",
    "scripts/Prepare-Sc55GeneratedLibrary.py",
    "scripts/Prepare-Mu10GeneratedLibrary.py",
    "scripts/Prepare-Mt32GeneratedLibrary.py",
    "scripts/Prepare-CanvasGeneratedLibrary.py",
    "scripts/Prepare-CanvasFullGeneratedLibrary.py",
    "scripts/Prepare-VirtualBankGeneratedLibrary.py",
    "scripts/Prepare-VirtualBankFullGeneratedLibrary.py",
    "scripts/CanvasNoiseFit.py",
    "scripts/CanvasFullNoiseFit.py",
    "scripts/Plan-CanvasWaveFits.py",
    "scripts/Plan-CanvasSetupLibrary.py",
    "scripts/Gm98NoiseFit.py",
    "scripts/VirtualFullNoiseFit.py",
    "scripts/Project-Gm98GeneratedControls.py",
    "scripts/Project-VirtualBankDriverTables.py",
    "config/version.json",
    "config/owner-media-inputs-v1.json",
    "config/la-tones-factory-v1.json",
    "config/la-tones-full-v2.json",
    "config/canvas-factory-v1.json",
    "config/canvas-full-factory-v2.json",
    "config/virtual-bank-factory-v1.json",
    "config/virtual-bank-full-v2.json",
    "docs/installer-missing-files.txt.in",
    "docs/licenses/Munt-SHA1-Notice.txt",
    "docs/licenses/Third-Party-Library-Notices.txt",
)
PROJECTOR_NOTICE_FILES = (
    "LICENSE",
    "docs/JUCE-LICENSE.md",
    "docs/EMUSC-COPYING",
    "docs/EMUSC-COPYING.LESSER",
    "docs/MUNT-COPYING.txt",
    "docs/MUNT-COPYING.LESSER.txt",
    "docs/licenses/TabulaSonora-spec-BSD-3-Clause.txt",
    "docs/licenses/QnD-Authored-Effects-MIT.txt",
    "docs/licenses/MooD-X-PSX.txt",
    "docs/licenses/Setup-Projector-Notices.md",
)


def copy_bundle(source, destination):
    subprocess.run(["/usr/bin/ditto", str(source), str(destination)], check=True, timeout=120,
                   capture_output=True, text=True, encoding="utf-8")


def publish(staged, output):
    output.mkdir(mode=0o700)
    moved = []
    try:
        for name in (APP_NAME, "support", RECEIPT_NAME):
            (staged / name).rename(output / name)
            moved.append(name)
    except BaseException:
        for name in reversed(moved):
            (output / name).rename(staged / name)
        output.rmdir()
        raise


def stage(app, projector, output, *, copy_app=copy_bundle):
    output = output.absolute()
    if os.path.lexists(output):
        raise FileExistsError("Choose a new staging output folder.")
    output_parent = output.parent.resolve(strict=True)
    output = output_parent / output.name
    if output.is_relative_to(app.resolve(strict=True)):
        raise ValueError("Choose a staging output outside the input application bundle.")

    version_bytes = (ROOT / "config/version.json").read_bytes()
    version = json.loads(version_bytes)["product_version"]
    app_hashes = app_inventory(app, version)
    validate_projector(projector, thin_only=True)
    binaries = {f"{APP_NAME}/{name}": digest for name, digest in app_hashes.items()}
    projector_relative = f"support/tools/{PROJECTOR_NAME}"
    binaries[projector_relative] = sha256(projector)

    with tempfile.TemporaryDirectory(prefix=".qnd-arm64-stage-", dir=output_parent) as temp:
        package = Path(temp) / "package"
        package.mkdir()
        copy_app(app, package / APP_NAME)
        (package / "support/tools").mkdir(parents=True)
        shutil.copy2(projector, package / projector_relative)
        validate_projector(package / projector_relative, thin_only=True)
        if app_inventory(package / APP_NAME, version) != app_hashes:
            raise ValueError("The standalone bundle changed while it was copied.")

        files = dict(binaries)
        for relative in SUPPORT_FILES + PROJECTOR_NOTICE_FILES:
            source = ROOT / relative
            if source.is_symlink() or not source.is_file() or not source.resolve().is_relative_to(ROOT):
                raise ValueError(f"Missing or redirected setup input: {relative}")
            name = (f"support/docs/licenses/{source.name}" if relative in PROJECTOR_NOTICE_FILES
                    else f"support/{relative}")
            destination = package / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            files[name] = sha256(source)
            shutil.copy2(source, destination)

        if any(sha256(package / relative) != expected for relative, expected in files.items()):
            raise ValueError("A staging input changed while it was copied.")
        if files["support/config/version.json"] != hashlib.sha256(version_bytes).hexdigest():
            raise ValueError("The setup version changed during staging.")
        receipt = {"schema": 1, "productVersion": version, "bundleId": BUNDLE_ID,
                   "architecture": "arm64", "distribution": "private-local", "files": files}
        (package / RECEIPT_NAME).write_text(json.dumps(receipt, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        publish(package, output)
    return output / RECEIPT_NAME


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True, help="Path to the built QnD standalone app")
    parser.add_argument("--projector", type=Path, required=True, help="Path to the native setup helper")
    parser.add_argument("--output", type=Path, required=True, help="New folder in the private outputs directory")
    args = parser.parse_args()
    if sys.platform != "darwin" or platform.machine() != "arm64":
        parser.exit(1, "Use arm64 Python on an Apple Silicon Mac to stage the app.\n")
    try:
        print(stage(args.app, args.projector, args.output))
    except (KeyError, ValueError, OSError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
