"""Manifest and Windows Installer identity checks for the single-file QnD Setup."""

import ctypes
from ctypes import wintypes
from hashlib import file_digest
import json
from pathlib import Path
import re

from WindowsPayload import read_package_property

UPGRADE_CODE = "{A132B004-457D-479C-B891-425C88C75CDE}"
HEX = re.compile(r"[a-f0-9]{64}")
WORKER = "program/QndProgramWorker.exe"
PROJECTOR = "support/tools/QndSc55CacheProjection.exe"


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def load_manifest(path, version):
    manifest = json.loads(path.read_bytes())
    if (manifest.get("schema") != 1 or manifest.get("version") != version
            or manifest.get("worker") != WORKER or manifest.get("projector") != PROJECTOR):
        raise ValueError("The Setup payload does not match this version.")
    files = manifest["files"]
    for member in (WORKER, PROJECTOR, "runtime/python.exe", "support/config/version.json"):
        if not HEX.fullmatch(files.get(member, "")):
            raise ValueError("Setup is missing a required payload record.")
    for member in (WORKER, PROJECTOR):
        verify_member(path, manifest, member)
    return manifest


def verify_member(path, manifest, member):
    file = path.parent / member
    if not file.is_file() or file.is_symlink() or digest(file) != manifest["files"][member]:
        raise ValueError(f"Setup could not verify {file.name}. Use a fresh copy of Setup.")
    return file


def legacy_installation():
    msi = ctypes.WinDLL("msi.dll", winmode=0x800)
    enumerate_related = msi.MsiEnumRelatedProductsW
    enumerate_related.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPWSTR]
    enumerate_related.restype = wintypes.UINT
    state = msi.MsiQueryProductStateW
    state.argtypes = [wintypes.LPCWSTR]
    state.restype = ctypes.c_int
    property_value = msi.MsiGetProductInfoW
    property_value.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
    property_value.restype = wintypes.UINT
    matches = []
    index = 0
    while True:
        code = ctypes.create_unicode_buffer(39)
        result = enumerate_related(UPGRADE_CODE, 0, index, code)
        if result == 259:
            break
        if result:
            raise ValueError("Setup could not check for an earlier QnD installation.")
        index += 1
        if state(code.value) != 5:
            continue
        record = {"productCode": code.value.upper()}
        for name, prop in (("version", "VersionString"), ("source", "InstallSource"),
                           ("packageName", "PackageName"), ("cachedPackage", "LocalPackage")):
            value = ctypes.create_unicode_buffer(32768)
            size = wintypes.DWORD(len(value))
            result = property_value(code.value, prop, value, ctypes.byref(size))
            record[name] = value.value if result == 0 else ""
        matches.append(record)
    if len(matches) > 1:
        raise ValueError("More than one older QnD install is registered. Remove the extra QnD entries in Windows Settings and try again.")
    return matches[0] if matches else None


def find_recovery(manifest, legacy):
    expected = manifest.get("legacy", {}).get(legacy["productCode"])
    if expected is None or expected["version"] != legacy["version"]:
        return None

    candidates = []
    if legacy.get("cachedPackage"):
        candidates.append(Path(legacy["cachedPackage"]))
    name = legacy.get("packageName")
    if legacy.get("source") and name and Path(name).name == name:
        candidates.append(Path(legacy["source"]) / name)
    for path in candidates:
        if not path.is_absolute():
            continue
        try:
            validate_recovery(path, manifest, legacy)
            return str(path)
        except (OSError, ValueError):
            continue
    return None


def validate_recovery(path, manifest, legacy):
    if not path.is_file() or path.suffix.lower() != ".msi":
        raise ValueError("Choose the original QnD MSI for recovery.")
    expected = manifest.get("legacy", {}).get(legacy["productCode"])
    if (expected is None or expected["version"] != legacy["version"]
            or digest(path) != expected["sha256"]
            or read_package_property(path, "UpgradeCode") != UPGRADE_CODE
            or read_package_property(path, "ProductCode") != legacy["productCode"]):
        raise ValueError("This MSI does not match the installed QnD. Choose the original installer for the version shown on Review.")
    return expected["sha256"]
