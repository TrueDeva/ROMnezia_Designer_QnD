"""Discover, verify and select previously prepared Windows sound libraries."""

import hashlib
import json
import os
from pathlib import Path
import runpy

from SetupMedia import (BANKS, CANVAS_FULL_PLANNER, CANVAS_FULL_ROSTER, CHECK, ROOT,
                        SYSTEM_TABLE_FILE, VIRTUAL_TABLE_PROJECTOR, VOICE_TABLE_FILE,
                        atomic_text, prepare_virtual_table_file, preparing, read_json, select_prepared,
                        verify_prepared, verify_virtual_tables, virtual_table_file)


MARKER = "generated-media-root.txt"
HISTORY = "library-history.json"
DESCRIPTORS = ("sample-ledger.json", "patch-metadata.json", "preparation-receipt.json")
LIBRARY_RECEIPT = "library-receipt.json"
DRIVER_TABLES = (
    (VOICE_TABLE_FILE, "SIDECAR", "virtualDriverTablesSha256"),
    (SYSTEM_TABLE_FILE, "SYSTEM", "virtualDriverSystemTablesSha256"),
)


def current_package(profile):
    marker = profile / MARKER
    if marker.is_file():
        payload = marker.read_bytes()
        encoding = "utf-16" if payload.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        path = Path(payload.decode(encoding).strip())
        if path.is_absolute():
            return path.resolve()
    return None


def history(profile):
    path = profile / HISTORY
    if not path.exists():
        return {}
    document = read_json(path)
    if not isinstance(document, dict) or document.get("schema") != 1:
        raise ValueError("Setup could not read its library history.")
    packages = document.get("packages")
    if not isinstance(packages, dict) or any(not isinstance(record, dict) for record in packages.values()):
        raise ValueError("Setup could not read its library history.")
    return packages


def description(path):
    ledger = read_json(path / DESCRIPTORS[0])
    preparation = read_json(path / DESCRIPTORS[2])
    settings = preparation["settings"]
    selected = [key for key in BANKS if key + "PatchesSha256" in ledger]
    summaries = {key: read_json(path / key / DESCRIPTORS[2])["summary"] for key in selected}
    return {
        "name": path.name, "banks": ["General MIDI", *(BANKS[key].label for key in selected)],
        "sounds": preparation["summary"]["patches"] + sum(item["patches"] for item in summaries.values()),
        "mode": settings["mode"], "fit": str(settings["fit"]),
        "date": int((path / DESCRIPTORS[2]).stat().st_mtime),
    }, summaries


def inspect_package(path, *, expected_identity=None):
    """Read the sealed descriptors and runtime files without fitting or moving anything."""
    if not path.is_dir():
        raise ValueError("This library folder is missing. Use Locate… to find it.")
    desc, summaries = description(path)
    contents = {}

    def digest(relative):
        file = path / relative
        if not file.is_file() or file.resolve(strict=True) != file:
            raise ValueError(f"The library file {relative} is missing or redirects elsewhere.")
        contents[relative] = CHECK["digest"](file)
        return contents[relative]

    media = {"cache": str(path)}
    for bank in ("gm98", *summaries):
        prefix = "" if bank == "gm98" else bank + "/"
        digest(prefix + DESCRIPTORS[0])
        digest(prefix + DESCRIPTORS[1])
        digest(prefix + DESCRIPTORS[2])
        digest(prefix + "setup-ledger.sha256")
        if (path / prefix / "setup-ledger.sha256").read_text(encoding="utf-8").strip() != contents[prefix + DESCRIPTORS[0]]:
            raise ValueError(f"The {bank} library differs from its saved ledger.")
    media["ledgerSha256"] = contents[DESCRIPTORS[0]]
    media.update({key: {"ledgerSha256": contents[key + "/" + DESCRIPTORS[0]]} for key in summaries})

    roster = {item["placement"]: item for item in read_json(ROOT / "config/owner-media-inputs-v1.json")["files"]}
    receipt_path = path / LIBRARY_RECEIPT
    if os.path.lexists(receipt_path):
        if not receipt_path.is_file() or receipt_path.resolve(strict=True) != receipt_path:
            raise ValueError("The library receipt redirects elsewhere.")
        try:
            receipt = read_json(receipt_path)
        except OSError as error:
            raise ValueError("Could not open library-receipt.json. Check file access and try again.") from error
        except ValueError as error:
            raise ValueError("The library receipt is damaged. Choose another library or prepare it again.") from error
        if not isinstance(receipt, dict) or receipt.get("schema") != 1:
            raise ValueError("This library receipt version is not supported.")
        declared = {item["file"]: item["sha256"] for bank in receipt["banks"] for item in bank["descriptors"]}
        expected = {key: value for key, value in contents.items() if not key.endswith("setup-ledger.sha256")}
        if declared != expected:
            raise ValueError("The library files differ from their preparation receipt.")
        expected_inputs = {"gm98": ("gm16.dls",), **{key: BANKS[key].placements for key in summaries}}
        if set(bank["bank"] for bank in receipt["banks"]) != set(expected_inputs):
            raise ValueError("The library receipt describes different banks.")
        for bank in receipt["banks"]:
            pinned = {(name, roster[name]["sha256"]) for name in expected_inputs[bank["bank"]]}
            declared_inputs = {(item["sourceRole"], item["sha256"]) for item in bank["inputs"]}
            if declared_inputs != pinned:
                raise ValueError("The library receipt describes different source files.")

    for key in summaries:
        for placement in BANKS[key].placements:
            filename = Path(placement).name
            if filename in BANKS[key].copy_controls and digest(key + "/" + filename) != roster[placement]["sha256"]:
                raise ValueError(f"The {BANKS[key].label} runtime ROM differs from its expected identity.")
    if "virtual" in summaries:
        tool = runpy.run_path(str(VIRTUAL_TABLE_PROJECTOR))
        for filename, prefix, field in DRIVER_TABLES:
            relative = "virtual/" + filename
            if os.path.lexists(path / relative):
                identity = tool[prefix + "_SHA256"]
                verify_virtual_tables(path / relative, identity, tool[prefix + "_BYTES"])
                digest(relative)
                media[field] = identity
    canvas = summaries.get("canvas", {})
    if canvas.get("family") == "canvas-full-v2":
        tool = runpy.run_path(str(CANVAS_FULL_PLANNER))
        pins = tool["projection_pins"](tool["load_roster"](CANVAS_FULL_ROSTER), "windows-x64")
        digest("canvas/canvas-full-controls.bin")
        media["canvasProjection"] = {"platform": "windows-x64", **pins, "planSha256": canvas["planSha256"]}
    def identity_for(files):
        return hashlib.sha256(json.dumps(files, sort_keys=True).encode("ascii")).hexdigest()

    identity = identity_for(contents)
    if expected_identity is not None and expected_identity != identity:
        # A previous Setup may have recorded this cache before exact sidecars were appended.
        voice = f"virtual/{VOICE_TABLE_FILE}"
        system = f"virtual/{SYSTEM_TABLE_FILE}"
        if not any(expected_identity == identity_for({file: sha for file, sha in contents.items() if file not in omitted})
                   for omitted in ((voice,), (system,), (voice, system))):
            raise ValueError("The folder does not match the saved library. The current selection was kept.")
    return {**desc, "identity": identity}, media


def list_packages(profile, assets):
    active = current_package(profile)
    saved = history(profile)
    paths = {Path(value) for value, record in saved.items() if "relocatedTo" not in record}
    folders = {assets, assets / "Libraries"}
    if active is not None:
        paths.add(active)
        if active.parent != active.parent.parent:
            folders.add(active.parent)
    for base in folders:
        if base.is_dir():
            paths.update(path.resolve() for path in base.iterdir()
                         if path.is_dir() and (path / "setup-ledger.sha256").is_file())
    rows = []
    for path in paths:
        row = dict(saved.get(str(path), {"name": path.name}))
        if path.is_dir():
            try:
                desc, _ = description(path)
                row.update(desc)
            except (OSError, ValueError, KeyError, TypeError):
                pass
        rows.append({**row, "path": str(path), "active": path == active, "present": path.is_dir()})
    rows.sort(key=lambda row: (not row["active"], -row.get("date", 0), row["path"].casefold()))
    return rows


def remember_selection(profile, path, record, saved, old_path=None):
    previous = current_package(profile)
    if previous is not None and previous != path and str(previous) not in saved:
        try:
            saved[str(previous)], _ = inspect_package(previous)
        except (OSError, ValueError, KeyError, TypeError):
            saved[str(previous)] = {"name": previous.name}
    if old_path is not None and old_path != path:
        # Keep the identity available for a retry if publishing the active path fails.
        saved[str(old_path)] = {**record, **saved.get(str(old_path), {}), "relocatedTo": str(path)}
    saved[str(path)] = record
    atomic_text(profile / HISTORY, json.dumps({"schema": 1, "packages": saved}, indent=2))


def supply_retained_virtual_tables(profile, media, projector):
    """Copy exact driver tables into the selected library while Setup holds the profile lock."""
    if media.get("virtual") is None or any(field not in media for _, _, field in DRIVER_TABLES):
        return False

    active = current_package(profile)
    if active is None:
        return False
    verify_prepared(media, projector, verify_native=True)
    donor = Path(media["cache"]).resolve(strict=True)
    record, active_media = inspect_package(active)
    if "virtual" not in active_media:
        return False
    saved = history(profile)
    previous = saved.get(str(active))
    tool = runpy.run_path(str(VIRTUAL_TABLE_PROJECTOR))
    for filename, prefix, _ in DRIVER_TABLES:
        source = virtual_table_file(donor, filename)
        verify_virtual_tables(source, tool[prefix + "_SHA256"], tool[prefix + "_BYTES"])
    for filename, prefix, _ in DRIVER_TABLES:
        source = virtual_table_file(donor, filename)
        prepare_virtual_table_file(virtual_table_file(active, filename),
                                   tool[prefix + "_SHA256"], tool[prefix + "_BYTES"], source.read_bytes)
    refreshed, retained_media = inspect_package(active)
    verify_prepared(retained_media, projector, verify_native=True)
    if previous is not None and previous.get("identity") == record["identity"]:
        saved[str(active)] = {**previous, **refreshed}
        atomic_text(profile / HISTORY, json.dumps({"schema": 1, "packages": saved}, indent=2))
    return True


def register_with_history(profile, media, projector):
    verify_prepared(media, projector, verify_native=True)
    path = Path(media["cache"]).resolve(strict=True)
    record, _ = inspect_package(path)
    remember_selection(profile, path, record, history(profile))
    return select_prepared(profile, path)


def manage(profile, assets, operation, projector, package=None, replacement=None, *, require_complete=False):
    if operation == "list":
        return {"status": "ready", "libraries": list_packages(profile, assets)}
    old_path = package.resolve()
    path = replacement.resolve() if replacement is not None else old_path
    with preparing(profile):
        saved = history(profile)
        active = current_package(profile)
        previous = saved.get(str(old_path), {})
        expected = previous.get("identity")
        if operation == "relink" and expected is None:
            try:
                expected = inspect_package(old_path)[0]["identity"]
            except (OSError, ValueError, KeyError, TypeError) as error:
                raise ValueError("No saved identity is available. Verify the new folder, then use Restore to select it explicitly.") from error
        record, media = inspect_package(path, expected_identity=expected)
        if require_complete and any(key not in media for key in BANKS):
            raise ValueError("This prepared library does not contain all six sound banks.")
        verify_prepared(media, projector, verify_native=True)
        selected = operation == "restore" or (operation == "relink" and active == old_path)
        if operation == "verify":
            saved[str(path)] = record
            atomic_text(profile / HISTORY, json.dumps({"schema": 1, "packages": saved}, indent=2))
        else:
            remember_selection(profile, path, record, saved, old_path if operation == "relink" else None)
            if selected:
                select_prepared(profile, path)
    return {"status": "ready", "library": {**record, "path": str(path)}, "selected": selected}
