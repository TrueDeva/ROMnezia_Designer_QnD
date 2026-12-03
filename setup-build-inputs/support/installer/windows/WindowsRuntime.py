"""Read the central x64 Visual C++ runtime required by the Windows payload."""

import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import struct

from SetupMedia import ROOT


DLL_NAMES = ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll")
MICROSOFT_DOWNLOAD = "https://aka.ms/vc14/vc_redist.x64.exe"


def native_system_directory():
    kernel = ctypes.WinDLL("kernel32", winmode=0x800)
    get_directory = kernel.GetSystemDirectoryW
    get_directory.argtypes = (wintypes.LPWSTR, wintypes.UINT)
    get_directory.restype = wintypes.UINT
    path = ctypes.create_unicode_buffer(32768)
    length = get_directory(path, len(path))
    if not length or length >= len(path):
        raise OSError("Could not find the Windows system runtime folder.")
    return Path(path.value)


def file_version(path):
    with path.open("rb") as stream:
        header = stream.read(64)
        if len(header) != 64 or header[:2] != b"MZ":
            raise ValueError("Invalid Windows runtime image")
        stream.seek(struct.unpack_from("<I", header, 60)[0])
        if stream.read(6) != b"PE\0\0\x64\x86":
            raise ValueError("The Windows runtime image is not x64")

    version = ctypes.WinDLL("version", winmode=0x800)
    size_of = version.GetFileVersionInfoSizeW
    size_of.argtypes = (wintypes.LPCWSTR, ctypes.POINTER(wintypes.DWORD))
    size_of.restype = wintypes.DWORD
    get_info = version.GetFileVersionInfoW
    get_info.argtypes = (wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p)
    get_info.restype = wintypes.BOOL
    query = version.VerQueryValueW
    query.argtypes = (ctypes.c_void_p, wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_void_p),
                      ctypes.POINTER(wintypes.UINT))
    query.restype = wintypes.BOOL

    filename = str(path)
    size = size_of(filename, None)
    if not size:
        raise ValueError("No Windows runtime version resource")
    data = ctypes.create_string_buffer(size)
    pointer = ctypes.c_void_p()
    length = wintypes.UINT()
    if not get_info(filename, 0, size, data) or not query(data, "\\", ctypes.byref(pointer), ctypes.byref(length)):
        raise ValueError("Unreadable Windows runtime version resource")
    if length.value < 52:
        raise ValueError("Truncated Windows runtime version resource")
    signature, _structure, high, low = struct.unpack("<IIII", ctypes.string_at(pointer, 16))
    if signature != 0xFEEF04BD:
        raise ValueError("Invalid Windows runtime version resource")
    return high >> 16, high & 0xffff, low >> 16, low & 0xffff


def prerequisites():
    policy = json.loads((ROOT / "config/windows-vc-runtime.json").read_bytes())
    minimum_text = policy["minimum_version"]
    minimum = tuple(map(int, minimum_text.split(".")))
    directory = native_system_directory()
    issues = {}
    for name in DLL_NAMES:
        try:
            installed = file_version(directory / name)
            if installed < minimum:
                issues[name] = "outdated"
        except FileNotFoundError:
            issues[name] = "missing"
        except (OSError, ValueError):
            issues[name] = "unreadable"
    return {
        "status": "required" if issues else "ready",
        "minimumVersion": minimum_text,
        "message": (
            "Install Microsoft Visual C++ Redistributable (x64), then check again."
            if issues else "Microsoft Visual C++ runtime is ready."
        ),
        "downloadUrl": MICROSOFT_DOWNLOAD,
        "issues": issues,
    }
