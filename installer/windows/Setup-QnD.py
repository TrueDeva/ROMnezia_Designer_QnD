"""Prepare the external QnD library and deploy the Windows payload."""

import argparse
import errno
import json
import os
from pathlib import Path
import subprocess
import sys

script_directory = Path(__file__).resolve().parent
sys.path[:0] = [str(script_directory), str(script_directory.parent)]
from SetupMedia import (BANKS, DEFAULT_SYNTHESIS_SEED, FIT_CHOICES, ROOT, guard_retained_virtual_library,
                        noise_seed_preview, preparation_paths, prepare, preparing, read_json, scan, synthesis_seed)
from AudioWarholPreparation import add_arguments as add_audio_warhol_arguments, recipe_from_args
from WindowsLibrary import current_package, inspect_package, manage, register_with_history, supply_retained_virtual_tables
from WindowsPayload import install_for_machine, require_matching_projector, require_windows_package
from WindowsRuntime import file_version, prerequisites


PROJECTOR = Path(__file__).resolve().parents[2] / "tools/QndSc55CacheProjection.exe"
PROFILE_FOLDER = Path("Gehenna2035") / "ROMneziaDesignerQnD"
# v0.4.59 passed playback of all six banks in both Audio-Warhol output modes.
# This compatibility applies to library preparation, with the MSI still paired to Setup.
ADDITIONAL_PREPARE_VERSIONS = {"0.4.63": {(0, 4, 59, 0)}}
# Preserve exact recipe compatibility across the media-module extraction and
# the earlier change to public sound-bank labels.
PREVIOUS_OPTIONAL_WRAPPER_HASHES = (
    "0ec462301b39e6f6cbd83182ab90a116b254d8dcb302ee57d0b032669583dad7",
    "e5a5cfe58620eff46e5ebaa045e761b26c98124eb29d8d0536083204044cba40",
)


def setup_package(args, version):
    msi = args.msi.resolve(strict=True)
    if not msi.is_file() or msi.name.casefold() != f"ROMnezia-QnD-{version}-win64-local.msi".casefold():
        raise ValueError("Choose the Windows MSI that matches this setup version.")
    require_windows_package(msi)
    return msi


def report_phase(args, phase):
    args.failure_stage = phase
    if getattr(args, "progress", False):
        print("QND_SETUP_PHASE " + phase, file=sys.stderr, flush=True)


def require_installed(version, fixture=None):
    bundle = fixture
    if bundle is None:
        common = os.environ.get("CommonProgramW6432") or os.environ["CommonProgramFiles"]
        bundle = Path(common) / "VST3" / "ROMneziaDesignerQnD.vst3"
    binary = bundle / "Contents" / "x86_64-win" / "ROMneziaDesignerQnD.vst3"
    if not binary.is_file():
        raise ValueError("QnD VST3 was not found. Choose Install QnD and prepare sounds.")
    try:
        installed = file_version(binary)
    except (OSError, ValueError) as error:
        raise ValueError("Setup could not read the installed QnD version.") from error
    if (installed != (*map(int, version.split(".")), 0)
            and installed not in ADDITIONAL_PREPARE_VERSIONS.get(version, ())):
        display_version = ".".join(map(str, installed[:3]))
        raise ValueError(f"Use Setup for QnD {display_version} to prepare sounds for this installation.")


def library_selection(args, root, media):
    report_phase(args, "select-library")
    try:
        return str(register_with_history(root, media, PROJECTOR)), None
    except (OSError, ValueError, KeyError, TypeError, subprocess.TimeoutExpired) as error:
        if not getattr(args, "complete_library", False) and args.action != "prepare-and-select":
            raise OSError("Program setup finished. The existing library selection was kept. Check the library and run Setup again.") from error
        return None, str(error)


def run_setup(args, msi, media):
    extract = args.action == "extract"
    if extract:
        image = args.image.resolve()
        if image.exists():
            raise ValueError("Choose a new folder for the administrative image")
        switch = "/a"
        properties = {"TARGETDIR": str(image)}
        profile = args.profile_root.resolve()
    else:
        switch = "/i"
        properties = {"ADDLOCAL": "VST3,Standalone"}
        profile = Path(os.environ["LOCALAPPDATA"])
    root = profile / PROFILE_FOLDER
    with preparing(root):
        # The old selection stays active until MSI and library registration both succeed.
        if not extract:
            supply_tables = None if media is None else lambda: supply_retained_virtual_tables(root, media, PROJECTOR)
            guard_retained_virtual_library(root, PROJECTOR, supply_tables)
        executable = Path(os.environ["SystemRoot"]) / "System32" / "msiexec.exe"
        parameters = subprocess.list2cmdline([switch, str(msi), "/qn", "/norestart"])
        # Windows Installer expects NAME="path with spaces".
        for name, value in properties.items():
            parameters += f" {name}={subprocess.list2cmdline([value])}"
        report_phase(args, "extract-programs" if extract else "install-programs")
        if extract:
            command = subprocess.list2cmdline([str(executable)]) + " " + parameters
            code = subprocess.run(command, executable=executable, timeout=300, check=False).returncode
        else:
            code = install_for_machine(executable, parameters)
        if code not in (0, 3010):
            raise OSError(f"Windows Installer did not complete ({code}).")
        registration = selection_error = None
        if media is not None and code == 0:
            registration, selection_error = library_selection(args, root, media)
    return {"windowsInstallerCode": code, "operation": "extracted" if extract else "installed",
            "rebootRequired": code == 3010, "registration": registration,
            "librarySelectionError": selection_error}


def rehearsal_profile(action):
    action.add_argument("--profile-root", type=Path)
    action.add_argument("--installed-bundle", type=Path, help=argparse.SUPPRESS)


def previous_la_tones_media(args, selected):
    if ("mt32" not in selected or args.action not in ("install", "extract", "prepare-and-select")
            or args.fresh_copy or args.provenance_parent is not None or recipe_from_args(args) is not None):
        return None
    profile = (getattr(args, "profile_root", None) or Path(os.environ["LOCALAPPDATA"])).resolve() / PROFILE_FOLDER
    try:
        active = current_package(profile)
        if active is None:
            return None
        record, media = inspect_package(active)
        if record["mode"] == args.mode and record["fit"] == args.fit:
            receipt = read_json(active / "library-receipt.json")
            if "audioWarhol" not in receipt and receipt.get("seed") == args.seed:
                return media
    except (OSError, ValueError, KeyError, TypeError):
        # A damaged previous library must not prevent a fresh preparation.
        return None
    return None


def audition_synthesis(args):
    from SetupSynthesisPreview import audition

    if args.source_folder is None or args.seed is None or args.audio_warhol_techniques is None:
        raise ValueError("Choose the original sounds, generate the noise seed, and select an Audio-Warhol technique.")
    directory = args.source_folder.resolve()
    if not directory.is_dir():
        raise ValueError("Choose an existing folder containing your original sound files.")
    source, _, _ = scan(directory, None, None, (), write_note=False)
    if source is None:
        raise ValueError("Setup needs the verified General MIDI sound files to play the comparison.")
    try:
        return audition(source, args.seed, args.mode, float(args.fit), args.audio_warhol_techniques, args.example)
    except RuntimeError as error:
        raise ValueError(f"Setup could not make the synthesis audition. {error}") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("prerequisites")
    noise = commands.add_parser("noise-seed", help="Generate or replay the starting-noise audition")
    noise.add_argument("--seed", type=synthesis_seed)
    rehearsal_profile(commands.add_parser("installed"))
    folders = commands.add_parser("validate-folders")
    folders.add_argument("library_parent", type=Path)
    folders.add_argument("--provenance-parent", type=Path)
    library = commands.add_parser("library")
    library.add_argument("operation", choices=("active", "list", "verify", "restore", "relink", "audition-synthesis"))
    library.add_argument("assets", type=Path)
    library.add_argument("--package", type=Path)
    library.add_argument("--replacement", type=Path)
    library.add_argument("--msi", type=Path)
    library.add_argument("--profile-root", type=Path)
    library.add_argument("--complete-library", action="store_true")
    library.add_argument("--source-folder", type=Path)
    library.add_argument("--fit", choices=FIT_CHOICES, default="0.999")
    library.add_argument("--seed", type=synthesis_seed)
    library.add_argument("--mode", choices=("residual", "approximation"), default="residual")
    library.add_argument("--audio-warhol-techniques", type=int, choices=range(1, 8))
    library.add_argument("--example", choices=("piano", "sustain", "percussion"), default="piano", help=argparse.SUPPRESS)
    for name in ("inspect", "prepare", "prepare-and-select", "install", "extract"):
        action = commands.add_parser(name)
        action.add_argument("source_folder" if name in ("inspect", "prepare", "prepare-and-select") else "msi", type=Path)
        action.add_argument("--save-note", type=Path)
        if name == "inspect":
            action.add_argument("--msi", type=Path, help="Check the selected MSI before inspecting its sound library")
            action.add_argument("--no-note", action="store_true")
            action.add_argument("--requirements-only", action="store_true")
        if name == "prepare-and-select":
            action.add_argument("--msi", type=Path, required=True)
            rehearsal_profile(action)
        if name in ("install", "extract"):
            action.add_argument("--source-folder", type=Path, help="Read the original sound files from this folder")
        if name != "inspect":
            action.add_argument("library_parent", type=Path)
            action.add_argument("--progress", action="store_true", help="Report setup stages on standard error")
            action.add_argument("--fit", choices=FIT_CHOICES, default="0.999")
            action.add_argument("--seed", type=synthesis_seed, default=DEFAULT_SYNTHESIS_SEED)
            action.add_argument("--mode", choices=("residual", "approximation"), default="residual")
            add_audio_warhol_arguments(action)
            action.add_argument("--provenance-parent", type=Path)
            action.add_argument("--minimum-free-bytes", type=int, default=0)
            action.add_argument("--fresh-copy", action="store_true")
            for bank in BANKS:
                action.add_argument("--include-" + bank, action="store_true")
        if name in ("install", "extract"):
            action.add_argument("--complete-library", action="store_true")
        if name == "install":
            action.add_argument("--programs-only", action="store_true")
        if name == "extract":
            action.add_argument("--image", type=Path, required=True)
            action.add_argument("--profile-root", type=Path, required=True)
            action.add_argument("--programs-only", action="store_true")
    args = parser.parse_args()
    try:
        if args.action == "noise-seed":
            print(json.dumps(noise_seed_preview(args.seed)))
            return 0
        fixture = getattr(args, "installed_bundle", None)
        if fixture is not None and args.profile_root is None:
            raise ValueError("An installed-bundle fixture requires an isolated profile.")
        if args.action == "installed":
            require_installed(read_json(ROOT / "config/version.json")["product_version"], fixture)
            print(json.dumps({"status": "ready"}))
            return 0
        if args.action == "validate-folders":
            for path in preparation_paths(args.library_parent, args.provenance_parent):
                if path is None:
                    continue
                existing = next((parent for parent in (path, *path.parents) if parent.exists()), None)
                if existing is None or not existing.is_dir():
                    raise ValueError(f"Choose a folder on an available drive. {path}")
            print(json.dumps({"status": "ready"}))
            return 0
        if args.action == "library":
            operation = args.operation
            if operation == "audition-synthesis":
                print(json.dumps(audition_synthesis(args)))
                return 0
            profile = (args.profile_root or Path(os.environ["LOCALAPPDATA"])).resolve() / PROFILE_FOLDER
            if operation == "active":
                active = current_package(profile)
                print(json.dumps({"status": "ready", "path": str(active) if active is not None and active.is_dir() else None}))
                return 0
            if operation != "list":
                if args.msi is None or args.package is None or (operation == "relink" and args.replacement is None):
                    raise ValueError("Choose the library folder and use the complete Windows Setup package.")
                if args.replacement is not None and operation != "relink":
                    raise ValueError("Only Locate can specify a replacement folder.")
                msi = setup_package(args, read_json(ROOT / "config/version.json")["product_version"])
                require_matching_projector(msi, PROJECTOR)
                runtime = prerequisites()
                if runtime["status"] != "ready":
                    raise ValueError(runtime["message"])
            print(json.dumps(manage(profile, args.assets.resolve(), operation, PROJECTOR,
                                    args.package, args.replacement, require_complete=args.complete_library)))
            return 0
        programs_only = getattr(args, "programs_only", False)
        complete = args.action == "prepare-and-select" or getattr(args, "complete_library", False)
        requested = tuple(BANKS) if complete else tuple(key for key in BANKS if getattr(args, "include_" + key, False))
        if programs_only and (requested or recipe_from_args(args) is not None):
            raise ValueError("Choose sound library preparation to add optional banks or Audio-Warhol.")
        if args.action != "extract" or not programs_only:
            runtime = prerequisites()
            if args.action == "prerequisites":
                print(json.dumps(runtime))
                return 0
            if runtime["status"] != "ready":
                print(json.dumps({**runtime, "status": "prerequisite_required"}))
                return 1
        msi = None
        check_pair = False
        if getattr(args, "msi", None) is not None:
            version = read_json(ROOT / "config/version.json")["product_version"]
            msi = setup_package(args, version)
            check_pair = args.action != "extract" or not programs_only
            if check_pair:
                require_matching_projector(msi, PROJECTOR)
            if args.action == "prepare-and-select":
                require_installed(version, fixture)
        directory = (args.source_folder or msi.parent).resolve() if msi else args.source_folder.resolve()
        if args.action != "inspect" and not programs_only:
            report_phase(args, "check-inputs")
        if not programs_only and not directory.is_dir():
            raise ValueError("Choose an existing folder containing your original sound files.")
        source, sidecars, report = scan(directory, args.save_note, PROJECTOR,
                                        requested if args.action != "inspect" else None,
                                        programs_only=programs_only,
                                        note_directory=msi.parent if msi else None,
                                        write_note=not (complete or getattr(args, "no_note", False)),
                                        requirements_only=getattr(args, "requirements_only", False))
        if args.action == "inspect":
            print(json.dumps(report))
            return 0
        if not programs_only:
            selected = {key: sidecars[key] for key in requested}
            for key in selected:
                if not complete and report[key]["status"] == "unavailable":
                    raise ValueError(f"This setup package cannot prepare {BANKS[key].label} sounds")
            if source is None or any(report[key]["status"] != "found" for key in selected):
                if complete:
                    report["status"] = "needs_media"
                print(json.dumps(report))
                return 2
            args.failure_stage = "prepare-library"
            report["media"] = prepare(source, report["input"], args, selected, PROJECTOR,
                                      PREVIOUS_OPTIONAL_WRAPPER_HASHES,
                                      report_phase=lambda phase: report_phase(args, phase),
                                      previous_media=previous_la_tones_media(args, selected))
        if args.action == "prepare-and-select":
            root = (args.profile_root or Path(os.environ["LOCALAPPDATA"])).resolve() / PROFILE_FOLDER
            with preparing(root):
                require_installed(version, fixture)
                registration, selection_error = library_selection(args, root, report["media"])
            report["payload"] = {"operation": "prepared", "rebootRequired": False,
                                 "registration": registration, "librarySelectionError": selection_error}
        elif msi is not None:
            if check_pair:
                require_matching_projector(msi, PROJECTOR)
            report["payload"] = run_setup(args, msi, report.get("media"))
        print(json.dumps(report))
        return 0
    except subprocess.CalledProcessError as error:
        details = (error.stderr or "").strip().splitlines()
        status = error.returncode & 0xffffffff
        if status in (0xC0000135, 0xC0000139):
            message = "The native setup helper could not load its runtime. Repair Microsoft Visual C++ Redistributable (x64) and retry."
        elif status == 0xC000007B:
            message = "The native setup helper could not load. Check that this is the complete Windows x64 setup package."
        else:
            message = details[-1] if details else str(error)
        print(json.dumps({"status": "failed", "message": message, "stage": getattr(args, "failure_stage", None)}))
        return 1
    except (OSError, ValueError, KeyError, TypeError, ModuleNotFoundError, subprocess.TimeoutExpired) as error:
        stage = getattr(args, "failure_stage", None)
        destination_failure = stage == "prepare-library" and isinstance(error, OSError) and error.errno in (
            errno.EACCES, errno.EPERM, errno.ENOSPC, errno.EROFS, errno.ENOTDIR, errno.EEXIST)
        message = "Choose a writable library folder with enough free space. " + str(error) if destination_failure else str(error)
        print(json.dumps({"status": "failed", "message": message, "stage": stage,
                          "target": "folder" if destination_failure else None}))
        return 1


if __name__ == "__main__":
    sys.exit(main())
