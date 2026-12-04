"""Prepare a local ROMnézia library and install the arm64 macOS standalone."""

import argparse
import json
import os
from pathlib import Path
import platform
import plistlib
import subprocess
import sys
import tempfile
from xml.parsers.expat import ExpatError


MAC_SETUP = Path(__file__).resolve().parent
sys.path[:0] = [str(MAC_SETUP), str(MAC_SETUP.parent)]
from SetupMedia import (BANKS, FIT_CHOICES, ROOT as SUPPORT_ROOT, guard_retained_virtual_library,
                        prepare, preparing, register_prepared, scan)
from ValidateArtifacts import APP_NAME, bind_staged_package, bundle_info, validate_bundle, validate_projector


PROFILE_PATH = Path("Library/Gehenna2035/ROMneziaDesignerQnD")


def copy_bundle(source, target):
    subprocess.run(["/usr/bin/ditto", str(source), str(target)], check=True,
                   capture_output=True, text=True, encoding="utf-8", timeout=300)


def marker_has_selection(marker, expected):
    return not marker.is_symlink() and marker.is_file() and marker.read_bytes() == expected


def install_app(bundle, applications, profile, version, media, projector, *, copy=copy_bundle,
                bound_package=None):
    target = applications / APP_NAME
    if applications.resolve().is_relative_to(bundle) or bundle.is_relative_to(target.resolve()):
        raise ValueError("Choose an application bundle outside its installation destination.")
    with preparing(applications), preparing(profile):
        existing = os.path.lexists(target)
        if existing:
            bundle_info(target)
        if bound_package is not None and media is None:
            bound_package.verify_projector(projector)
            guard_retained_virtual_library(profile, projector)
        marker = profile / "generated-media-root.txt" if media else None
        expected_selection = (str(Path(media["cache"])) + "\n").encode("utf-8") if media else None
        marker_already_selected = marker is not None and marker_has_selection(marker, expected_selection)
        work = Path(tempfile.mkdtemp(prefix=".romnezia-setup-", dir=applications))
        staged = work / APP_NAME
        backup = work / "previous" / APP_NAME
        publishing = False
        try:
            copy(bundle, staged)
            if bound_package is None:
                validate_bundle(staged, version)
            else:
                bound_package.verify_app(staged, version)
                bound_package.verify_projector(projector)
            if existing:
                bundle_info(target)
                backup.parent.mkdir()
                target.rename(backup)
            elif os.path.lexists(target):
                raise FileExistsError("An application appeared at the install destination.")
            publishing = True
            staged.rename(target)
            registration = register_prepared(profile, media, projector, verify_native=True) if media else None
        except BaseException:
            try:
                published = publishing and not os.path.lexists(staged) and os.path.lexists(target)
                # The atomic marker replacement commits the app and library as a pair.
                committed = (published and marker is not None and not marker_already_selected
                             and marker_has_selection(marker, expected_selection))
                if published and not committed:
                    target.rename(staged)
                if not committed and backup.exists():
                    if os.path.lexists(target):
                        raise FileExistsError("The previous application cannot be restored to an occupied destination.")
                    backup.rename(target)
            except OSError as error:
                raise OSError(f"Application rollback needs attention. Setup files remain at {work}.") from error
            if not committed:
                raise
            registration = marker
        finally:
            try:
                work.rmdir()
            except OSError:
                pass  # Retain a previous bundle or incomplete staged copy for recovery.
    return {"operation": "installed", "application": str(target),
            "previousApplication": str(backup) if existing else None,
            "registration": str(registration) if registration is not None else None}


def installation_paths(rehearsal):
    home = Path.home().resolve()
    if rehearsal is None:
        return home / "Applications", home / PROFILE_PATH
    root = rehearsal.resolve()
    destinations = ((home / "Applications").resolve(), (home / PROFILE_PATH).resolve())
    if any(root.is_relative_to(path) or path.is_relative_to(root) for path in destinations):
        raise ValueError("Choose a separate rehearsal folder outside the installed application and profile.")
    targets = (root / "Applications", root / PROFILE_PATH)
    if any(not path.resolve().is_relative_to(root) for path in targets):
        raise ValueError("The rehearsal application or profile points outside its folder.")
    return targets


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     epilog="To uninstall the standalone, move its app from Applications to Trash.")
    commands = parser.add_subparsers(dest="action", required=True)
    for action in ("inspect", "prepare", "install"):
        command = commands.add_parser(action)
        command.add_argument("sidecar_directory", type=Path)
        command.add_argument("--projector", type=Path, required=True, help="Path to the native setup helper")
        command.add_argument("--save-note", type=Path)
        if action == "inspect":
            continue
        command.add_argument("--library-parent", type=Path, required=action == "prepare")
        command.add_argument("--provenance-parent", type=Path)
        command.add_argument("--mode", choices=("residual", "approximation"), default="residual")
        command.add_argument("--fit", choices=FIT_CHOICES, default="0.999")
        command.add_argument("--minimum-free-bytes", type=int, default=0)
        for bank in BANKS:
            command.add_argument("--include-" + bank, action="store_true")
        if action == "install":
            command.add_argument("--app", type=Path, required=True)
            command.add_argument("--programs-only", action="store_true")
            command.add_argument("--rehearsal-root", type=Path, help="Isolate the application and profile under this folder")

    args = parser.parse_args()
    try:
        programs_only = getattr(args, "programs_only", False)
        requested = tuple(bank for bank in BANKS if getattr(args, "include_" + bank, False))
        if programs_only and requested:
            raise ValueError("Choose sound library preparation to add optional banks.")
        projector = args.projector.absolute()
        if sys.platform == "darwin" and projector.exists() and not programs_only:
            if platform.machine() != "arm64":
                raise ValueError("Use a native arm64 Python for sound library preparation.")
            if args.action != "install":
                validate_projector(projector)
        if args.action == "install":
            if sys.platform != "darwin":
                raise ValueError("Install must run on macOS.")
            application = args.app.resolve(strict=True)
            version = json.loads((SUPPORT_ROOT / "config/version.json").read_bytes())["product_version"]
            bound_package = bind_staged_package(application, projector, version)
            applications, profile = installation_paths(args.rehearsal_root)
            if args.library_parent is None:
                args.library_parent = profile / "Libraries"
            target = applications / APP_NAME
            if not programs_only:
                for parent in (args.library_parent, args.provenance_parent):
                    if parent is not None and any(parent.resolve().is_relative_to(path)
                                                  for path in (application, target.resolve())):
                        raise ValueError("Choose library and provenance locations outside the application.")
            if args.rehearsal_root is not None:
                rehearsal = args.rehearsal_root.resolve()
                if any(path is not None and not path.resolve().is_relative_to(rehearsal)
                       for path in (args.library_parent, args.provenance_parent)):
                    raise ValueError("Choose library and provenance locations inside the rehearsal folder.")

        source, sidecars, report = scan(args.sidecar_directory.resolve(strict=True), args.save_note, projector,
                                        requested if args.action != "inspect" else None,
                                        programs_only=programs_only)
        if args.action == "inspect":
            print(json.dumps(report))
            return 0
        if args.action == "install":
            if report["version"] != version:
                raise ValueError("The setup version changed during installation.")
            if os.path.lexists(target):
                bundle_info(target)
        if not programs_only:
            for bank in requested:
                if report[bank]["status"] == "unavailable":
                    raise ValueError(f"This setup cannot prepare {BANKS[bank].label} sounds.")
            if source is None or any(report[bank]["status"] != "found" for bank in requested):
                print(json.dumps(report))
                return 2
            if args.minimum_free_bytes < 0:
                raise ValueError("The free-space minimum must be nonnegative.")
            report["media"] = prepare(source, report["input"], args,
                                      {bank: sidecars[bank] for bank in requested}, projector)
        if args.action == "install":
            report["payload"] = install_app(application, applications, profile, report["version"],
                                            report.get("media"), projector, bound_package=bound_package)
        print(json.dumps(report))
        return 0
    except subprocess.CalledProcessError as error:
        lines = (error.stderr or "").strip().splitlines()
        print(json.dumps({"status": "failed", "message": lines[-1] if lines else str(error)}))
        return 1
    except (OSError, ValueError, KeyError, ImportError, ExpatError,
            plistlib.InvalidFileException, subprocess.TimeoutExpired) as error:
        print(json.dumps({"status": "failed", "message": str(error)}))
        return 1
    except KeyboardInterrupt:
        print(json.dumps({"status": "cancelled", "message": "Setup cancelled."}))
        return 130


if __name__ == "__main__":
    sys.exit(main())
