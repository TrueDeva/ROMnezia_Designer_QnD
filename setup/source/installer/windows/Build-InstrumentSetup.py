"""Build the local single-file QnD Setup from an already qualified Windows payload."""

import argparse
from hashlib import file_digest
import json
import ntpath
import os
from pathlib import Path
import shutil
from struct import pack_into, unpack_from
import subprocess
import sys
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile, ZipInfo

from ProgramPackage import PROJECTOR, WORKER, UPGRADE_CODE
from WindowsPayload import read_package_property

REPO = Path(__file__).resolve().parents[2]
SDK = Path("C:/Program Files/dotnet/dotnet.exe")
NUGET = Path.home() / ".nuget/packages"
PORTABLE_RUNTIME_LOCK_SHA256 = "642e98106ac890eb18a123cc14756454f3a78e8c5bc6465c44ed1a9476d695f7"
TOOLCHAIN = {
    ".NET": "10.0.11",
    "NSIS": "3.13, zlib",
    "Python": "3.12.10",
    "NumPy": "1.26.4",
}
LEGACY_PINS = Path(__file__).parent / "nsis/LegacyPackages.json"


def sha(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def read(path):
    return json.loads(path.read_bytes())


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def run(arguments, output, log_name, timeout=180):
    env = os.environ.copy()
    scratch = output / "dotnet-private"
    scratch.mkdir(exist_ok=True)
    env.update(DOTNET_CLI_HOME=str(scratch), DOTNET_CLI_TELEMETRY_OPTOUT="1", DOTNET_NOLOGO="1",
               NUGET_PACKAGES=str(NUGET))
    log = output / log_name
    with log.open("wb") as stream:
        result = subprocess.run([str(arg) for arg in arguments], cwd=output, env=env,
                                stdout=stream, stderr=subprocess.STDOUT, timeout=timeout)
    if result.returncode:
        print(log.read_text(encoding="utf-8", errors="replace")[-10000:], file=sys.stderr)
        raise SystemExit(result.returncode)


def recovery_index(packages):
    trusted = {pin["productCode"]: pin for pin in read(LEGACY_PINS)["packages"]}
    records = {}
    for package in packages:
        code = read_package_property(package, "ProductCode")
        version = read_package_property(package, "ProductVersion")
        checksum = sha(package)
        if (read_package_property(package, "UpgradeCode") != UPGRADE_CODE
                or trusted.get(code) != {"productCode": code, "version": version, "sha256": checksum}):
            raise ValueError(f"Unknown QnD recovery MSI: {package.name}")
        records[code] = {"version": version, "sha256": checksum}
    return records


def zip_entry(archive, name, source, method):
    header = ZipInfo(name)
    header.compress_type = method
    with source.open("rb") as data, archive.open(header, "w") as member:
        shutil.copyfileobj(data, member, length=1024 * 1024)


def portable_support_members(portable):
    members = {}
    for directory in ("support", "notices"):
        for item in sorted((portable / directory).rglob("*")):
            relative = item.relative_to(portable)
            # First-party Python caches can retain the workstation filename
            # in their code objects. The pinned runtime is staged separately.
            if "__pycache__" in relative.parts or item.suffix.lower() in {".pyc", ".pyo"}:
                continue
            if item.is_file() and item.name != "WiXUI-MS-RL-Notice.txt":
                members[relative.as_posix()] = item
    return members


def neutralize_codeview_paths(data):
    """Keep RSDS identities while dropping absolute paths from the win-x64 apphost."""
    if len(data) < 64 or data[:2] != b"MZ":
        raise ValueError("Setup has an invalid DOS header.")
    pe, = unpack_from("<I", data, 60)
    optional = pe + 24
    if pe < 64 or optional > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("Setup has an invalid PE header.")
    section_count, = unpack_from("<H", data, pe + 6)
    optional_size, = unpack_from("<H", data, pe + 20)
    section_table = optional + optional_size
    table_end = section_table + section_count * 40
    if table_end > len(data) or optional_size < 112 or unpack_from("<H", data, optional)[0] != 0x20B:
        raise ValueError("Setup has an invalid PE32+ optional header or section table.")
    directory_count, = unpack_from("<I", data, optional + 108)
    directories = optional + 112
    if directories + directory_count * 8 > section_table:
        raise ValueError("Setup has a truncated data directory table.")
    if directory_count <= 6:
        return False
    certificate = unpack_from("<II", data, directories + 4 * 8)
    debug_rva, debug_size = unpack_from("<II", data, directories + 6 * 8)
    if (debug_rva, debug_size) == (0, 0):
        return False
    if not debug_rva or not debug_size or debug_size % 28:
        raise ValueError("Setup has an invalid debug directory size or address.")

    sections = [unpack_from("<III", data, offset + 12)
                for offset in range(section_table, table_end, 40)]

    def file_offset(rva, size):
        # Restrict edits to section bytes, outside both the PE headers and the bundle overlay.
        matches = [raw + rva - start for start, raw_size, raw in sections
                   if start <= rva and rva - start + size <= raw_size
                   and table_end <= raw and raw + raw_size <= len(data)]
        if len(matches) != 1:
            raise ValueError("Setup debug data does not resolve to one file-backed section.")
        return matches[0]

    debug_start = file_offset(debug_rva, debug_size)
    debug_end = debug_start + debug_size
    edits = []
    for offset in range(debug_start, debug_end, 28):
        kind, size, rva, pointer = unpack_from("<IIII", data, offset + 12)
        if kind != 2:
            continue
        if size < 4 or pointer != file_offset(rva, size) or (
                pointer < debug_end and pointer + size > debug_start):
            raise ValueError("Setup has an invalid CodeView record.")
        if data[pointer:pointer + 4] != b"RSDS":
            continue
        start = pointer + 24  # Signature, GUID and age precede the PDB path.
        end = data.find(b"\0", start, pointer + size)
        if end < 0:
            raise ValueError("Setup has an unterminated CodeView PDB path.")
        path = bytes(data[start:end])
        if ntpath.isabs(path) or path.startswith((b"/", b"\\")):
            basename = ntpath.basename(path)
            if not basename:
                raise ValueError("Setup has a CodeView location without a PDB filename.")
            edits.append((start, end, basename))

    if not edits:
        return False
    if any(certificate):
        raise ValueError("Sanitize Setup before Authenticode signing.")
    for start, end, basename in edits:
        data[start:end] = basename.ljust(end - start, b"\0")
    checksum_offset = optional + 64
    if unpack_from("<I", data, checksum_offset)[0]:
        pack_into("<I", data, checksum_offset, 0)
        last_word = len(data) - len(data) % 2
        checksum = sum(memoryview(data)[:last_word].cast("H"))
        if last_word != len(data):
            checksum += data[-1]
        while checksum >> 16:
            checksum = (checksum & 0xFFFF) + (checksum >> 16)
        pack_into("<I", data, checksum_offset, checksum + len(data))
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qualified-build", type=Path, required=True)
    parser.add_argument("--compiler", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--legacy", type=Path, action="append", default=[])
    args = parser.parse_args()
    base = args.qualified_build.resolve(strict=True)
    compiler = args.compiler.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(output).free < 500_900_000_000:
        raise ValueError("Keep at least 500 GB free on the QnD build drive.")
    portable = base / "package"
    native = read(base / "native-qualification.json")
    version = native["version"]
    for pin in native["built"][:3]:
        relative = pin["path"].split("/Release/", 1)[1]
        if sha(base / "payload" / relative) != pin["sha256"]:
            raise ValueError(f"Unqualified product file {relative}")
    version_record = portable / "support/config/version.json"
    if read(version_record)["product_version"] != version:
        raise ValueError("The program binaries and Setup version differ.")
    members = {}
    lockdown = portable / "runtime/runtime-lock.json"
    if sha(lockdown) != PORTABLE_RUNTIME_LOCK_SHA256:
        raise ValueError("The portable runtime lock does not match the qualified lock.")
    for relative, expected in read(lockdown)["files"].items():
        item = portable / "runtime" / relative
        if sha(item) != expected:
            raise ValueError(f"Runtime file differs: {relative}")
        members[f"runtime/{relative}"] = item
    members["runtime/runtime-lock.json"] = lockdown
    members.update(portable_support_members(portable))
    members["support/installer/SetupMedia.py"] = REPO / "installer/SetupMedia.py"
    for name in ("Setup-QnD.py", "WindowsPayload.py", "ProgramPackage.py"):
        members[f"support/installer/windows/{name}"] = Path(__file__).with_name(name)
    projector = members[PROJECTOR]
    if sha(projector) != native["built"][3]["sha256"]:
        raise ValueError("The native preparation helper is from a different build.")

    worker = output / "program" / "QndProgramWorker.exe"
    worker.parent.mkdir(exist_ok=True)
    run([sys.executable, Path(__file__).parent / "nsis/Build-ProgramWorker.py", "--compiler", compiler,
         "--payload", base / "payload", "--output", worker, "--version", version],
        output, "worker-build.log")
    members[WORKER] = worker
    nsis_notice = Path(__file__).parent / "nsis/NSIS-Notice.txt"
    members[f"notices/{nsis_notice.name}"] = nsis_notice
    members["notices/fraunces-OFL.txt"] = REPO / "assets/fonts/fraunces-OFL.txt"
    manifest = {"schema": 1, "version": version, "worker": WORKER, "projector": PROJECTOR,
                "legacy": recovery_index(args.legacy),
                "files": {name: sha(item) for name, item in sorted(members.items())}}

    manifest_file = output / "payload-manifest.json"
    write(manifest_file, manifest)
    bundle = output / "setup-payload.zip"
    with ZipFile(bundle, "w", compresslevel=6) as archive:
        zip_entry(archive, manifest_file.name, manifest_file, ZIP_DEFLATED)
        for name, item in sorted(members.items()):
            zip_entry(archive, name, item, ZIP_STORED if name == WORKER else ZIP_DEFLATED)
    with ZipFile(bundle) as archive:
        if archive.testzip() is not None:
            raise ValueError("Setup payload compression failed verification.")

    project = Path(__file__).parent / "wizard/ROMneziaQnD.Setup.csproj"
    artwork = sorted((project.parent / "art").glob("instrument-case-*.png"))
    if not artwork:
        raise ValueError("Setup instrument case artwork is missing.")
    staged_artwork = output / "embedded-art"
    run([sys.executable, "-B", REPO / "scripts/Stage-EmbeddedPng.py",
         "--output-dir", staged_artwork, *artwork], output, "stage-artwork.log")
    release = output / "package"
    run([SDK, "publish", project, "-c", "Release", "-r", "win-x64", "--self-contained", "true",
         "-p:RuntimeFrameworkVersion=10.0.11", "-p:PublishSingleFile=true",
         "-p:IncludeNativeLibrariesForSelfExtract=true", "-p:EnableCompressionInSingleFile=true",
         "-p:DebugType=None", "-p:EnableSingleFileAnalyzer=false", f"-p:QndSetupVersionRecord={version_record}",
         f"-p:QndSetupPayload={bundle}", f"-p:QndInstrumentCaseArtRoot={staged_artwork}",
         f"-p:BaseIntermediateOutputPath={output/'obj'}/",
         f"-p:BaseOutputPath={output/'bin'}/", f"-p:RestoreSources={NUGET}", "-p:NuGetAudit=false",
         "--disable-build-servers", "-o", release], output, "setup-publish.log")
    launcher = release / "ROMnezia-QnD-Setup.exe"
    if set(path.name for path in release.iterdir()) != {launcher.name}:
        raise ValueError("The publish directory is not a single executable.")
    launcher_data = bytearray(launcher.read_bytes())
    if neutralize_codeview_paths(launcher_data):
        launcher.write_bytes(launcher_data)
    del launcher_data
    run([launcher, "--check-package"], output, "launcher-check.log", timeout=90)
    write(output / "setup-inventory.json", {
        "version": version, "windows": "11 x64", "reviewOnly": True,
        "launcher": {"name": launcher.name, "sha256": sha(launcher), "bytes": launcher.stat().st_size},
        "manifestSha256": sha(manifest_file), "toolchain": TOOLCHAIN,
        "license": {"QnD": "AGPL-3.0-only", "NSIS": "zlib/libpng",
                    ".NET": "MIT runtime and included third-party notices",
                    "Python": "PSF and included third-party notices", "NumPy": "BSD-3-Clause",
                    "Fraunces": "OFL-1.1", "artwork": "Original ROMnézia artwork"},
        "productFiles": native["built"], "legacyRecoveryPackagesIncluded": False,
        "installerExtractionVerified": True,
    })
    print(launcher)


if __name__ == "__main__":
    main()
