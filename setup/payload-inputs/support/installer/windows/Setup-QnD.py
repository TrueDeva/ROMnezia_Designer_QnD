"""Prepare the external QnD library and deploy the Windows payload."""

import argparse
import errno
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

script_directory = Path(__file__).resolve().parent
sys.path[:0] = [str(script_directory), str(script_directory.parent)]
from SetupMedia import (BANKS, CHECK, DEFAULT_SYNTHESIS_SEED, FIT_CHOICES, ROOT, guard_retained_virtual_library,
                        noise_seed_preview, preparation_paths, prepare, preparing, read_json, scan, synthesis_seed)
from AudioWarholPreparation import add_arguments as add_audio_warhol_arguments, recipe_from_args
from WindowsLibrary import current_package, inspect_package, manage, register_with_history, supply_retained_virtual_tables
from WindowsPayload import install_for_machine, require_matching_projector, require_windows_package
from WindowsRuntime import file_version, prerequisites
from ProgramPackage import WORKER, find_recovery, legacy_installation, load_manifest, validate_recovery, verify_member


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


def run_deployment(args, manifest, media):
    legacy = legacy_installation()
    recovery = args.legacy_recovery
    if bool(legacy) != bool(recovery):
        raise ValueError("The earlier QnD installation changed. Return to Review and check it again.")

    if legacy:
        expected = validate_recovery(recovery, manifest, legacy)

    worker = verify_member(args.payload_manifest, manifest, WORKER)
    root = Path(os.environ["LOCALAPPDATA"]) / PROFILE_FOLDER
    with preparing(root):
        supply_tables = None if media is None else lambda: supply_retained_virtual_tables(root, media, PROJECTOR)
        guard_retained_virtual_library(root, PROJECTOR, supply_tables)
        report_phase(args, "install-programs")
        # NSIS FileFunc expects a quoted value after the equals sign.
        parameters = "/S" if not recovery else f'/S /LEGACY="{recovery.resolve(strict=True)}" /LEGACY-SHA256={expected}'
        code = install_for_machine(worker, parameters)
        if code not in (0, 3010):
            details = {
                32: "Close QnD and any DAW using it, then choose Install to retry.",
                1602: "Installation was cancelled. Choose Install to retry.",
                1610: "Setup cannot safely identify or replace the earlier QnD files.",
                1618: "Another installation is still running. Wait for it to finish and try again.",
                1619: "Setup could not verify the recovery copy. Return to Review before trying the update again.",
                1627: "A previous QnD replacement still needs recovery. Restart Windows, then run this Setup again.",
                1638: "A newer version of QnD is already installed.",
            }
            raise OSError(details.get(code, f"Program installation could not finish ({code})."))
        registration = selection_error = None
        if media is not None and code == 0:
            registration, selection_error = library_selection(args, root, media)
    return {"installerCode": code, "operation": "installed", "rebootRequired": code == 3010,
            "registration": registration, "librarySelectionError": selection_error}


def previous_la_tones_media(args, selected):
    if ("mt32" not in selected or args.action not in ("install", "extract", "prepare-and-select", "deploy")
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

    if args.source_folder is None or args.seed is None:
        raise ValueError("Choose the original sounds and generate the starting noise first.")
    if not args.audition_standard_only and args.audio_warhol_techniques is None:
        raise ValueError("Choose at least one Audio-Warhol technique for the comparison.")
    directory = args.source_folder.resolve()
    if not directory.is_dir():
        raise ValueError("Choose an existing folder containing your original sound files.")
    tone = args.audition_tone
    sc55 = tone is not None and tone.startswith("sc55-")
    options = (args.seed, args.mode, float(args.fit), args.audio_warhol_techniques, args.example)
    try:
        if sc55:
            _, sidecars, report = scan(directory, None, PROJECTOR, ("sc55",), write_note=False)
            if report["sc55"]["status"] != "found":
                raise ValueError("Setup needs the verified 55 Series files to play this preview. Scan the source folder again.")
            with tempfile.TemporaryDirectory(prefix="qnd-sc55-audition-") as staged:
                originals = Path(staged)
                for item, original in sidecars["sc55"]:
                    target = originals / item["filename"]
                    shutil.copyfile(original, target)
                    if not CHECK["exact_file"](target, item):
                        raise ValueError(f'{item["filename"]} changed during Setup. Scan the source folder again.')
                return audition(originals, *options, tone=tone, projector=PROJECTOR,
                                standard_only=args.audition_standard_only)
        source, _, _ = scan(directory, None, None, (), write_note=False)
        if source is None:
            raise ValueError("Setup needs the verified General MIDI sound files to play this preview.")
        return audition(source, *options, tone=tone, standard_only=args.audition_standard_only)
    except RuntimeError as error:
        raise ValueError(f"Setup could not make the synthesis audition. {error}") from error


def add_library_recipe_arguments(parser):
    parser.add_argument("--fit", choices=FIT_CHOICES, default="0.999")
    parser.add_argument("--seed", type=synthesis_seed, default=DEFAULT_SYNTHESIS_SEED)
    parser.add_argument("--mode", choices=("residual", "approximation"), default="residual")
    add_audio_warhol_arguments(parser)
    parser.add_argument("--provenance-parent", type=Path)
    parser.add_argument("--minimum-free-bytes", type=int, default=0)
    parser.add_argument("--fresh-copy", action="store_true")


def check_writable_destination(path, folder_name):
    existing = next((parent for parent in (path, *path.parents) if parent.exists()), None)
    if existing is None or not existing.is_dir():
        raise OSError(errno.ENOTDIR, f"Choose a {folder_name} on an available drive.", path)
    try:
        candidate = existing / (".qnd-write-check-" + os.urandom(16).hex())
        # Make one attempt. The Windows tempfile helper can treat access denied
        # as a name collision and retry every candidate in this directory.
        os.close(os.open(candidate, os.O_CREAT | os.O_EXCL | os.O_WRONLY | os.O_TEMPORARY, 0o600))
    except OSError as error:
        raise OSError(error.errno, f"Setup cannot write to this folder. Choose a writable {folder_name}.", path) from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--payload-manifest", type=Path, help=argparse.SUPPRESS)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("prerequisites")
    commands.add_parser("installation-state")
    recovery = commands.add_parser("validate-recovery")
    recovery.add_argument("legacy_recovery", type=Path)
    noise = commands.add_parser("noise-seed", help="Generate or replay the starting-noise audition")
    noise.add_argument("--seed", type=synthesis_seed)
    rehearsal_profile(commands.add_parser("installed"))
    folders = commands.add_parser("validate-folders")
    folders.add_argument("library_parent", type=Path)
    folders.add_argument("--source-folder", type=Path)
    add_library_recipe_arguments(folders)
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
    library.add_argument("--audition-tone", choices=("gm-piano", "sc55-piano", "sc55-picked-bass", "sc55-snare",
                                                      "gm-crystal", "gm-seashore", "gm-helicopter"))
    library.add_argument("--audition-standard-only", action="store_true")
    library.add_argument("--example", choices=("piano", "sustain", "percussion"), default="piano", help=argparse.SUPPRESS)
    for name in ("inspect", "prepare", "prepare-and-select", "install", "extract", "deploy"):
        action = commands.add_parser(name)
        if name != "deploy":
            action.add_argument("source_folder" if name in ("inspect", "prepare", "prepare-and-select") else "msi", type=Path)
        else:
            action.add_argument("--legacy-recovery", type=Path)
        action.add_argument("--save-note", type=Path)
        if name == "inspect":
            action.add_argument("--msi", type=Path, help="Check the selected MSI before inspecting its sound library")
            action.add_argument("--no-note", action="store_true")
            action.add_argument("--requirements-only", action="store_true")
        if name == "prepare-and-select":
            action.add_argument("--msi", type=Path)
            rehearsal_profile(action)
        if name in ("install", "extract", "deploy"):
            action.add_argument("--source-folder", type=Path, help="Read the original sound files from this folder")
        if name != "inspect":
            action.add_argument("library_parent", type=Path)
            action.add_argument("--progress", action="store_true", help="Report setup stages on standard error")
            add_library_recipe_arguments(action)
            for bank in BANKS:
                action.add_argument("--include-" + bank, action="store_true")
        if name in ("install", "extract", "deploy"):
            action.add_argument("--complete-library", action="store_true")
        if name in ("install", "deploy"):
            action.add_argument("--programs-only", action="store_true")
        if name == "extract":
            action.add_argument("--image", type=Path, required=True)
            action.add_argument("--profile-root", type=Path, required=True)
            action.add_argument("--programs-only", action="store_true")
    args = parser.parse_args()
    manifest = None
    try:
        version = read_json(ROOT / "config/version.json")["product_version"]
        if args.payload_manifest:
            manifest = load_manifest(args.payload_manifest, version)
        if args.action in ("installation-state", "validate-recovery", "deploy") and manifest is None:
            raise ValueError("Use the complete QnD Setup executable.")
        if args.action == "installation-state":
            legacy = legacy_installation()
            if legacy is not None:
                legacy["recoveryPath"] = find_recovery(manifest, legacy)
            print(json.dumps({"status": "ready", "legacy": legacy}))
            return 0
        if args.action == "validate-recovery":
            legacy = legacy_installation()
            if legacy is None:
                raise ValueError("The earlier QnD installation was removed. Return to Review and check it again.")
            validate_recovery(args.legacy_recovery, manifest, legacy)
            print(json.dumps({"status": "ready", "version": legacy["version"]}))
            return 0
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
            args.failure_stage = "validate-folders"
            root, provenance = preparation_paths(args.library_parent, args.provenance_parent)
            check_writable_destination(root, "library destination")
            if provenance is not None:
                check_writable_destination(provenance, "working-waveforms folder")
            if args.source_folder is None:
                print(json.dumps({"status": "ready"}))
                return 0
            source, sidecars, report = scan(args.source_folder.resolve(), None, PROJECTOR, tuple(BANKS),
                                            write_note=False)
            if source is None or any(report[key]["status"] != "found" for key in BANKS):
                report["status"] = "needs_media"
                print(json.dumps(report))
                return 2
            selected = {key: sidecars[key] for key in BANKS}
            result = prepare(source, report["input"], args, selected, PROJECTOR,
                             PREVIOUS_OPTIONAL_WRAPPER_HASHES, validate_only=True)
            print(json.dumps(result))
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
                if ((args.msi is None and manifest is None) or args.package is None
                        or (operation == "relink" and args.replacement is None)):
                    raise ValueError("Choose the library folder and use the complete Windows Setup package.")
                if args.replacement is not None and operation != "relink":
                    raise ValueError("Only Locate can specify a replacement folder.")
                if manifest is None:
                    msi = setup_package(args, version)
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
            if manifest is None and msi is None:
                raise ValueError("Use the complete QnD Setup package.")
            require_installed(version, fixture)
        origin = getattr(args, "source_folder", None)
        directory = (origin or (msi.parent if msi else Path.cwd())).resolve()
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
        elif args.action == "deploy":
            report["payload"] = run_deployment(args, manifest, report.get("media"))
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
        destination_failure = stage in ("prepare-library", "validate-folders") and isinstance(error, OSError) and error.errno in (
            errno.EACCES, errno.EPERM, errno.ENOSPC, errno.EROFS, errno.ENOTDIR, errno.EEXIST)
        if destination_failure and error.errno == errno.ENOSPC:
            message = "There is not enough free space to prepare this library. Choose another destination."
        elif destination_failure and stage == "validate-folders":
            message = error.strerror
        elif destination_failure:
            message = "Choose a writable library folder with enough free space."
        else:
            message = str(error)
        print(json.dumps({"status": "failed", "message": message, "stage": stage,
                          "target": "folder" if destination_failure else None}))
        return 1


if __name__ == "__main__":
    sys.exit(main())
