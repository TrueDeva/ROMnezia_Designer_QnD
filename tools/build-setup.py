"""Rebuild ROMnezia QnD 1.0.1 Setup from the matching source archive."""

import argparse
from hashlib import file_digest
from importlib.util import module_from_spec, spec_from_file_location
import json
import os
from pathlib import Path
import shutil
import sys
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[1]
SETUP = ROOT / "setup"
SOURCE = SETUP / "source"
INPUTS = SETUP / "payload-inputs"
PROJECTOR = "support/tools/QndSc55CacheProjection.exe"
MSI_INDEX = SOURCE / "installer/windows/nsis/LegacyPackages.json"


def sha256(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def read_json(path):
    return json.loads(path.read_bytes())


def check(path, expected):
    if not path.is_file() or sha256(path) != expected:
        raise ValueError(f"Missing or mismatched input: {path}")


def copy(source, destination, expected):
    check(source, expected)
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)


def stage_runtime(python, numpy, destination, lock_path):
    lock = read_json(lock_path)
    check(python, lock["interpreter"]["sha256"])
    check(numpy, lock["numpy"]["sha256"])
    site_packages = destination / "Lib/site-packages"
    with ZipFile(python) as archive:
        archive.extractall(destination)
    with ZipFile(numpy) as archive:
        archive.extractall(site_packages)
    (destination / "python312._pth").write_bytes(
        b"python312.zip\r\n.\r\nLib\\site-packages\r\n..\\support\\scripts\r\n"
    )
    # The reviewed runtime retained this empty wheel marker after extraction.
    (site_packages / "numpy-1.26.4-cp312-cp312-win_amd64.whl").touch()
    actual = {item.relative_to(destination).as_posix() for item in destination.rglob("*") if item.is_file()}
    if actual != set(lock["files"]):
        missing, extra = set(lock["files"]) - actual, actual - set(lock["files"])
        raise ValueError(f"Runtime inventory differs. Missing: {sorted(missing)}; extra: {sorted(extra)}")
    for relative, expected in lock["files"].items():
        check(destination / relative, expected)
    shutil.copyfile(lock_path, destination / "runtime-lock.json")


def stage_product(native_build, destination):
    qualification_path = native_build / "native-qualification.json"
    qualification = read_json(qualification_path)
    if qualification["version"] != "1.0.1" or qualification["status"] != "PASS":
        raise ValueError("Build the qualified Windows 1.0.1 native targets first.")
    standalone, vst3, module_info, projector = qualification["built"]
    for product in (standalone, vst3, module_info):
        relative = product["path"].split("/Release/", 1)[1]
        copy(native_build / product["path"], destination / "payload" / relative, product["sha256"])
    copy(native_build / projector["path"], destination / "package" / PROJECTOR, projector["sha256"])
    shutil.copyfile(qualification_path, destination / "native-qualification.json")


def build_installer(prepared, output, compiler, dotnet, nuget_packages, locked_legacy):
    builder = SOURCE / "installer/windows/Build-InstrumentSetup.py"
    sys.path.insert(0, str(builder.parent))
    module_spec = spec_from_file_location("qnd_setup_builder", builder)
    module = module_from_spec(module_spec)
    module_spec.loader.exec_module(module)
    module.SDK = dotnet
    module.NUGET = nuget_packages

    # The original build tested the recovery installers and stored only their
    # identities in Setup. Reuse those validated identities without old binaries.
    pins = read_json(MSI_INDEX)
    trusted_legacy = {
        pin["productCode"]: {"version": pin["version"], "sha256": pin["sha256"]}
        for pin in pins["packages"]
    }
    if pins["upgradeCode"] != module.UPGRADE_CODE or trusted_legacy != locked_legacy:
        raise ValueError("Legacy recovery identities differ from the original Setup manifest.")
    module.recovery_index = lambda _: trusted_legacy
    sys.argv = [str(builder), "--qualified-build", str(prepared), "--compiler", str(compiler),
                "--output", str(output)]
    module.main()
    result = read_json(output / "payload-manifest.json")
    if result["legacy"] != locked_legacy:
        raise ValueError("The rebuilt payload has a different recovery index.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native-build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--compiler", type=Path, help="NSIS 3.13 makensis.exe")
    parser.add_argument("--dotnet", type=Path, default=shutil.which("dotnet"))
    parser.add_argument("--nuget-packages", type=Path, default=Path.home() / ".nuget/packages")
    parser.add_argument("--python-archive", type=Path, required=True)
    parser.add_argument("--numpy-wheel", type=Path, required=True)
    parser.add_argument("--prepare-only", action="store_true", help="verify and assemble inputs only")
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists():
        parser.error("Choose a new output directory.")
    if not args.prepare_only and (not args.compiler or not args.dotnet):
        parser.error("Specify NSIS makensis.exe and install or specify the .NET SDK.")
    lock = read_json(SETUP / "build-lock.json")
    runtime_lock = SETUP / "runtime-lock.json"
    check(runtime_lock, lock["runtimeLockSha256"])
    prepared = output / "inputs"
    for relative, expected in lock["supportFiles"].items():
        copy(INPUTS / relative, prepared / "package" / relative, expected)
    stage_product(args.native_build.resolve(), prepared)
    stage_runtime(args.python_archive, args.numpy_wheel, prepared / "package/runtime", runtime_lock)
    if args.prepare_only:
        print(f"Verified Setup inputs at {prepared}")
    else:
        scratch = output / "build-state"
        for variable, folder in (("LOCALAPPDATA", "local"), ("APPDATA", "roaming"),
                                 ("DOTNET_BUNDLE_EXTRACT_BASE_DIR", "bundle"),
                                 ("TEMP", "temp"), ("TMP", "temp")):
            path = scratch / folder
            path.mkdir(parents=True, exist_ok=True)
            os.environ[variable] = str(path)
        build_installer(prepared, output / "setup", args.compiler.resolve(), args.dotnet.resolve(),
                        args.nuget_packages.resolve(), lock["legacy"])


if __name__ == "__main__":
    main()
