"""Validate the native binaries used by private macOS setup."""

from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import plistlib
import struct
from xml.parsers.expat import ExpatError


APP_NAME = "ROMneziaDesignerQnD.app"
BUNDLE_ID = "audio.gehenna.romnezia.designer.qnd"
PROJECTOR_NAME = "QndSc55CacheProjection"
RECEIPT_NAME = "staging-receipt.json"
APP_ICON = "Contents/Resources/AppIcon.icns"
RECENT_FILES_NIB = "Contents/Resources/RecentFilesMenuTemplate.nib"
# JUCE copies this resource verbatim from its pinned CMake inputs.
RECENT_FILES_NIB_SHA256 = "718eb4c5a3a5564dd832ae9a36cf649f3ef257ce896dd921693eeb6101bd008a"
ARM64 = 0x0100000C
THIN_64 = b"\xcf\xfa\xed\xfe"
FAT_FORMATS = {
    b"\xca\xfe\xba\xbe": struct.Struct(">IIIII"),
    b"\xbe\xba\xfe\xca": struct.Struct("<IIIII"),
    b"\xca\xfe\xba\xbf": struct.Struct(">IIQQII"),
    b"\xbf\xba\xfe\xca": struct.Struct("<IIQQII"),
}


def arm64_executable(path, *, thin_only=False):
    def valid_slice(stream, offset, size):
        stream.seek(offset)
        header = stream.read(32)
        if size < 32 or len(header) != 32 or header[:4] != THIN_64:
            return False
        cpu, _, filetype, commands, command_bytes = struct.unpack_from("<5I", header, 4)
        return cpu == ARM64 and filetype == 2 and commands * 8 <= command_bytes <= size - 32

    with path.open("rb") as stream:
        size = os.fstat(stream.fileno()).st_size
        prefix = stream.read(8)
        if prefix[:4] == THIN_64:
            return valid_slice(stream, 0, size)
        layout = FAT_FORMATS.get(prefix[:4])
        if thin_only or layout is None or len(prefix) != 8:
            return False
        count = int.from_bytes(prefix[4:], "little" if layout.format.startswith("<") else "big")
        if not 0 < count <= 64:
            return False
        table = stream.read(count * layout.size)
        if len(table) != count * layout.size:
            return False
        return any(cpu == ARM64 and 8 + len(table) <= offset <= size - length
                   and valid_slice(stream, offset, length)
                   for cpu, _, offset, length, *_ in layout.iter_unpack(table))


def validate_projector(projector, *, thin_only=False):
    if (projector.name != PROJECTOR_NAME or projector.is_symlink() or not projector.is_file()
            or not os.access(projector, os.X_OK) or not arm64_executable(projector, thin_only=thin_only)):
        raise ValueError(f"Choose the native arm64 {PROJECTOR_NAME} executable.")


def bundle_info(bundle):
    if bundle.is_symlink() or not bundle.is_dir() or bundle.suffix.lower() != ".app":
        raise ValueError("Choose a QnD application bundle.")
    info = (bundle / "Contents/Info.plist").resolve(strict=True)
    if not info.is_relative_to(bundle.resolve()):
        raise ValueError("The application metadata points outside the bundle.")
    try:
        with info.open("rb") as source:
            metadata = plistlib.load(source)
    except (plistlib.InvalidFileException, ExpatError) as error:
        raise ValueError("The application Info.plist is invalid.") from error
    if (not isinstance(metadata, dict) or metadata.get("CFBundleIdentifier") != BUNDLE_ID
            or metadata.get("CFBundlePackageType") != "APPL"):
        raise ValueError("Expected the ROMnézia Designer QnD standalone bundle.")
    return metadata


def validate_bundle(bundle, version, *, thin_only=False) -> Path:
    return _validate_bundle(bundle, bundle_info(bundle), version, thin_only=thin_only)


def _validate_bundle(bundle, info, version, *, thin_only):
    if info.get("CFBundleShortVersionString") != version or info.get("CFBundleVersion") != version:
        raise ValueError(f"Choose a QnD application matching setup version {version}.")
    root = bundle.resolve()
    for path in bundle.rglob("*"):
        if path.is_symlink() and not path.resolve(strict=True).is_relative_to(root):
            raise ValueError("The application contains a link outside the bundle.")
    name = info.get("CFBundleExecutable")
    if not isinstance(name, str) or not name or name in (".", "..") or "/" in name or "\\" in name:
        raise ValueError("The application executable name is invalid.")
    executable = bundle / "Contents/MacOS" / name
    if not executable.is_file() or not os.access(executable, os.X_OK) or not arm64_executable(executable, thin_only=thin_only):
        raise ValueError("The application is missing its arm64 executable.")
    return executable


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def app_inventory(app, version):
    info = bundle_info(app)
    executable = _validate_bundle(app, info, version, thin_only=True).relative_to(app).as_posix()
    if executable != "Contents/MacOS/ROMneziaDesignerQnD":
        raise ValueError("The standalone executable name does not match the QnD build target.")
    # With no icon inputs, pinned JUCE writes an empty CFBundleIconFile.
    # Older staging fixtures omit that key and still require the standard icon.
    icon_name = info.get("CFBundleIconFile", "AppIcon.icns")
    if icon_name not in ("", "AppIcon.icns") or info.get("CFBundleIconName", "") != "":
        raise ValueError("The application declares an unsupported bundle icon.")
    required_files = {
        executable, "Contents/Info.plist", "Contents/PkgInfo", RECENT_FILES_NIB,
    }
    if icon_name:
        required_files.add(APP_ICON)
    allowed_files = required_files | {APP_ICON, "Contents/_CodeSignature/CodeResources"}
    allowed_dirs = {"Contents", "Contents/MacOS", "Contents/Resources", "Contents/_CodeSignature"}
    present = {}
    for path in app.rglob("*"):
        relative = path.relative_to(app).as_posix()
        if path.is_symlink():
            raise ValueError(f"Unexpected link in the application bundle: {relative}")
        if relative in allowed_files and path.is_file():
            present[relative] = sha256(path)
        elif relative not in allowed_dirs or not path.is_dir():
            raise ValueError(f"Unexpected path in the application bundle: {relative}")
    if not required_files <= present.keys():
        missing = ", ".join(sorted(required_files - present.keys()))
        raise ValueError(f"The application bundle is missing required files: {missing}")
    if present[RECENT_FILES_NIB] != RECENT_FILES_NIB_SHA256:
        raise ValueError("The application's RecentFilesMenuTemplate.nib does not match the pinned JUCE resource.")
    return present


@dataclass(frozen=True)
class StagedPackage:
    app_files: dict[str, str]
    projector_sha256: str

    def verify_app(self, app, version):
        if app_inventory(app, version) != self.app_files:
            raise ValueError("The standalone application does not match its staging receipt.")

    def verify_projector(self, projector):
        validate_projector(projector, thin_only=True)
        if sha256(projector) != self.projector_sha256:
            raise ValueError("The setup helper does not match the application's staging receipt.")


def bind_staged_package(app, projector, version):
    receipt = app.parent / RECEIPT_NAME
    if app.name != APP_NAME or receipt.is_symlink() or not receipt.is_file():
        raise ValueError("Choose the staged QnD application with its staging receipt.")
    contents = json.loads(receipt.read_bytes())
    if (not isinstance(contents, dict) or contents.get("schema") != 1
            or contents.get("productVersion") != version or contents.get("bundleId") != BUNDLE_ID
            or contents.get("architecture") != "arm64" or contents.get("distribution") != "private-local"):
        raise ValueError("The staging receipt does not describe this QnD setup version.")
    files = contents.get("files")
    if not isinstance(files, dict) or not isinstance(files.get(f"support/tools/{PROJECTOR_NAME}"), str):
        raise ValueError("The staging receipt is missing the paired setup helper.")
    prefix = f"{APP_NAME}/"
    package = StagedPackage(
        {name.removeprefix(prefix): digest for name, digest in files.items() if name.startswith(prefix)},
        files[f"support/tools/{PROJECTOR_NAME}"],
    )
    package.verify_app(app, version)
    package.verify_projector(projector)
    return package
