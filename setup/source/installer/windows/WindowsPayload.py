"""Check the selected Windows MSI format and native Setup helper binding."""

from contextlib import ExitStack
import ctypes
from ctypes import wintypes
from hashlib import file_digest
import re


MSI_PROJECTOR_PROPERTY = "QndSetupProjectorSha256"
MSI_FORMAT_PROPERTY = "QndPackageFormat"
ERROR_NO_MORE_ITEMS = 259


def read_package_property(package, property_name):
    installer = ctypes.WinDLL("msi.dll", winmode=0x800)
    handle = wintypes.UINT
    handle_out = ctypes.POINTER(handle)

    def api(name, *arguments):
        method = getattr(installer, name)
        method.argtypes = arguments
        method.restype = wintypes.UINT
        return method

    def check(result):
        if result:
            raise ValueError("Setup could not read the selected Windows MSI.")

    open_db = api("MsiOpenDatabaseW", wintypes.LPCWSTR, wintypes.LPCWSTR, handle_out)
    open_view = api("MsiDatabaseOpenViewW", handle, wintypes.LPCWSTR, handle_out)
    execute = api("MsiViewExecute", handle, handle)
    fetch = api("MsiViewFetch", handle, handle_out)
    read = api("MsiRecordGetStringW", handle, wintypes.UINT, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD))
    close_view = api("MsiViewClose", handle)
    close = api("MsiCloseHandle", handle)

    with ExitStack() as handles:
        database = handle()
        check(open_db(str(package), None, ctypes.byref(database)))  # MSIDBOPEN_READONLY
        handles.callback(close, database)
        view = handle()
        query = f"SELECT `Value` FROM `Property` WHERE `Property` = '{property_name}'"
        check(open_view(database, query, ctypes.byref(view)))
        handles.callback(close, view)
        check(execute(view, 0))
        handles.callback(close_view, view)
        record = handle()
        result = fetch(view, ctypes.byref(record))
        if result == ERROR_NO_MORE_ITEMS:
            return None
        check(result)
        handles.callback(close, record)
        value = ctypes.create_unicode_buffer(65)
        length = wintypes.DWORD(len(value))
        check(read(record, 1, value, ctypes.byref(length)))
        return value.value


def require_windows_package(package):
    if (read_package_property(package, MSI_FORMAT_PROPERTY) != "Standalone+VST3"
            or read_package_property(package, "ALLUSERS") != "1"):
        raise ValueError("Choose the Windows installer for the standalone and VST3 that came with this setup.")


def install_for_machine(executable, parameters):
    """Run Windows Installer with UAC while the Setup runner keeps its user profile."""
    class ShellExecuteInfo(ctypes.Structure):
        _fields_ = [
            ("size", wintypes.DWORD), ("mask", wintypes.ULONG), ("window", wintypes.HWND),
            ("verb", wintypes.LPCWSTR), ("file", wintypes.LPCWSTR),
            ("parameters", wintypes.LPCWSTR), ("directory", wintypes.LPCWSTR),
            ("show", ctypes.c_int), ("instance", wintypes.HINSTANCE),
            ("id_list", wintypes.LPVOID), ("class_name", wintypes.LPCWSTR),
            ("class_key", wintypes.HKEY), ("hot_key", wintypes.DWORD),
            ("icon_or_monitor", wintypes.HANDLE), ("process", wintypes.HANDLE),
        ]

    shell = ctypes.WinDLL("shell32.dll", winmode=0x800, use_last_error=True)
    kernel = ctypes.WinDLL("kernel32.dll", winmode=0x800, use_last_error=True)
    shell.ShellExecuteExW.argtypes = [ctypes.POINTER(ShellExecuteInfo)]
    shell.ShellExecuteExW.restype = wintypes.BOOL
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    kernel.GetExitCodeProcess.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL
    request = ShellExecuteInfo(ctypes.sizeof(ShellExecuteInfo), 0x440, None, "runas",
                               str(executable), parameters, None, 0)
    if not shell.ShellExecuteExW(ctypes.byref(request)):
        if ctypes.get_last_error() == 1223:
            raise OSError("Administrator approval was cancelled. Choose Install to retry.")
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        if not request.process or kernel.WaitForSingleObject(request.process, 0xFFFFFFFF) != 0:
            raise OSError("Setup could not wait for Windows Installer.")
        code = wintypes.DWORD()
        if not kernel.GetExitCodeProcess(request.process, ctypes.byref(code)):
            raise ctypes.WinError(ctypes.get_last_error())
        return code.value
    finally:
        if request.process:
            kernel.CloseHandle(request.process)


def require_matching_projector(package, projector):
    expected = read_package_property(package, MSI_PROJECTOR_PROPERTY)
    if (not expected or not re.fullmatch(r"[0-9A-Fa-f]{64}", expected)
            or not projector.is_file() or projector.is_symlink()):
        raise ValueError("Use the complete Setup package that came with this MSI.")
    with projector.open("rb") as stream:
        actual = file_digest(stream, "sha256").hexdigest()
    if actual != expected.lower():
        raise ValueError("The selected MSI and Setup helper come from different packages.")
