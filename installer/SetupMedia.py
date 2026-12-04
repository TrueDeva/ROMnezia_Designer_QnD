"""Validate and prepare the external sound library for QnD setup."""

from contextlib import contextmanager, nullcontext
from dataclasses import dataclass
import base64
import errno
import hashlib
import io
import json
import os
from pathlib import Path
import platform
import runpy
import secrets
import shutil
import subprocess
import sys
import tempfile
import wave


ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "scripts"
sys.path.insert(0, str(SCRIPTS))
from AudioWarholPreparation import recipe_from_args, recipe_options, tool_digest

CHECK = runpy.run_path(str(SCRIPTS / "Check-OwnerMedia.py"))
PREPARER = SCRIPTS / "Prepare-Gm98GeneratedLibrary.py"
CANVAS_FULL_PREPARER = SCRIPTS / "Prepare-CanvasFullGeneratedLibrary.py"
CANVAS_FULL_PLANNER = SCRIPTS / "Plan-CanvasSetupLibrary.py"
CANVAS_FULL_ROSTER = ROOT / "config/canvas-full-factory-v2.json"
CANVAS_FULL_PATCH_COUNT = 2543
CANVAS_FULL_WAVE_COUNT = 3587
CANVAS_FULL_TIMEOUT = 46 * 60
VIRTUAL_TABLE_PROJECTOR = SCRIPTS / "Project-VirtualBankDriverTables.py"
VIRTUAL_FULL_PREPARER = SCRIPTS / "Prepare-VirtualBankFullGeneratedLibrary.py"
VIRTUAL_FULL_FITTER = SCRIPTS / "VirtualFullNoiseFit.py"
VIRTUAL_FULL_ROSTER = ROOT / "config/virtual-bank-full-v2.json"
VIRTUAL_FULL_PATCH_COUNT = 1845
VIRTUAL_FULL_WAVE_COUNT = 1001
VIRTUAL_FULL_PROJECTION = {
    "platform": "windows-x64",
    "mapSha256": "28f00f47d8ff1ad22bc81911a12165a9fd24f09d58e15632acfadf0b055a06c9",
    "metadataSha256": "a9e95ded1ac12e35d751bf5fc734b84745bf84af0e3fbb4f0f8c7b6c06cb30a7",
    "controlsSha256": "3a30d1b871b7487e8e5acacb486834bdcb70210e32c75dc33e6d9d57a90f4441",
}
PREVIOUS_MEDIA_WRAPPER = "bd086e7c3a9542335b76c7004679ea2ea567a9e99f7a533fa24f364335727ec6"
PREVIOUS_REGISTRATION_WRAPPER = "ba108616eb2b929fe370df8f4897eb986138dd83b37d2c3a234b48ca006afdb5"
# Keep the prepared-library recipe identity when only installation policy changes.
PREPARED_LIBRARY_RECIPE_REVISION = "d7f14ff0b2cacf00edd0cdec63e976e4025979b830ccabeb15f95f50a2e68f1c"
# Prior verified Virtual Bank recipes used the same sample and control bytes.
PREVIOUS_VIRTUAL_PROJECTORS = (
    "82f97e8c0d49ed93ad7fdcf1b8a78ddf7a2cc286ea94c2ef5ff189ec39e81611",
    "0994e905a9e5c6b9a40d88c6f7b2c23ed8ef9db2ce34ddbef885770508b33d35",
)
PREVIOUS_VIRTUAL_PREPARER = "b1389520fe64cd66bb9a345a753924d383eb26d10bc7504a864c71b74988f11d"
# These Windows projectors produced the retained, verified full libraries at fit 0.999.
PREVIOUS_FULL_LIBRARY_PROJECTORS = {
    "residual": "e0013a7eb8c53b0fccb0c9e5daa57f82cc7c28348db94b1ea4375b1c0807877d",
    "approximation": "8823683645a1c90e1b15d764eba214f2d66113548475ad562dcd971c9275d00e",
}
# The first Setup helper with owner-projected voice tables used this recipe.
PREVIOUS_VOICE_MEDIA_WRAPPER = "a693209f62696b707c1200d47fa16dbb75510e27d77c39b9b8905c41af301a74"
PREVIOUS_VOICE_PROJECTOR = "d7ff90c97906ba650f281dd08ce5da0ee7bbabc5030ea535c87e50f51db17321"
PREVIOUS_VOICE_TABLE_TOOL = "7e46d7f7ce3ece79d9e2ae7a652a679070e818426fb3348f69bb17345597482d"
VOICE_TABLE_FILE = "virtual-driver-tables.bin"
SYSTEM_TABLE_FILE = "virtual-driver-system.bin"
FIT_CHOICES = ("0.9", "0.99", "0.999", "0.999999999")
DEFAULT_SYNTHESIS_SEED = 917


def synthesis_seed(value):
    seed = int(value)
    if not 0 <= seed < 2**32:
        raise ValueError("The synthesis seed must be an unsigned 32-bit integer.")
    return seed


def noise_seed_preview(seed=None):
    """Audition the first GM98 working stream before it is fitted to any target."""
    import numpy as np

    seed = secrets.randbits(32) if seed is None else synthesis_seed(seed)
    fit = runpy.run_path(str(SCRIPTS / "Gm98NoiseFit.py"))
    rate = 48000
    frames = rate * 5 // 4
    conversion = fit["Conversion"](frames, None)
    # The GM98 preparer uses SeedSequence([seed, index]) and Gaussian working
    # noise. Play index 0 with audition gain in place of reference-wave gain.
    rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence([seed, 0])))
    working = rng.normal(0, 1, conversion.size)
    samples = conversion.down(working)
    samples *= 10**(-27 / 20) / np.sqrt(np.mean(samples**2))
    edge = np.linspace(0, 1, rate * 15 // 1000)
    samples[:edge.size] *= edge
    samples[-edge.size:] *= edge[::-1]
    pcm = np.rint(np.clip(samples, -1, 1) * 32767).astype("<i2")
    output = io.BytesIO()
    with wave.open(output, "wb") as audio:
        audio.setparams((1, 2, rate, 0, "NONE", "not compressed"))
        audio.writeframes(pcm.tobytes())
    return {"seed": seed, "wav": base64.b64encode(output.getvalue()).decode("ascii")}


@dataclass(frozen=True)
class SoundBank:
    label: str
    preparer: Path
    placements: tuple[str, ...]
    patches: int
    waves: int
    copy_controls: tuple[str, ...] = ()
    direct_options: tuple[str, ...] = ()


SC55_CONTROLS = ("control.rom", "cpu.rom")
LA_TONES_FACTORY_METADATA = "5047134e859b93329718538c141564ac16d45f295614e63124f54590dcc291f8"
LA_TONES_FULL_METADATA = "1c376f13a01c1f2e444460bafd0491ab1f4978f2b56eeaab63a5bd2577dac074"
LA_TONES_FULL_PATCH_COUNT = 159
LA_TONES_FULL_WAVE_COUNT = 128
MU10_OBOE_FULL_METADATA = "042545922b80e3d5a0e13d0ca112686fc4310322e7ed6ad74e05fab6e1df74e1"
MU10_OBOE_MAPS = {
    "d7f4aabbec838c8b869f11c5f2a02e5a3647d1fde90a0b8c24d0677e7ce997eb":
        ("594093dca8d9686a0875946c6afbb79bf0643d34ab7a5e0120d4c8606809cc6a", 6, 8),
    MU10_OBOE_FULL_METADATA:
        ("667f580f0698cbe14ec61dea50e012f4c35618a093259495bd7b2e12b7d0f1b5", 7, 9),
}
BANKS = {
    "sc55": SoundBank("55 Series", SCRIPTS / "Prepare-Sc55GeneratedLibrary.py",
                     tuple("SC-55/v1.21/" + name for name in (*SC55_CONTROLS, "wave-a.rom", "wave-b.rom", "wave-c.rom")),
                     396, 993, SC55_CONTROLS),
    "mu10": SoundBank("Experimental Oboe", SCRIPTS / "Prepare-Mu10GeneratedLibrary.py", ("xs289a0.ic07", "xr709a0.ic11"),
                     1, 8),
    "mt32": SoundBank("LA Tones", SCRIPTS / "Prepare-Mt32GeneratedLibrary.py",
                     ("Roland-LA/MT-32/old-v1.07/control.rom", "Roland-LA/MT-32/old-v1.07/pcm.rom"),
                     5, 28, ("control.rom",)),
    "canvas": SoundBank("Studio Bank and 88 Series", SCRIPTS / "Prepare-CanvasGeneratedLibrary.py",
                        ("SC-88/v1.00/control.bin", "SC-88/v1.00/wave.bin",
                         "Sound-Canvas-VA/v1.1.6-reference/SCCore.dll"), 6, 72,
                        direct_options=("--control", "--wave", "--studio")),
    "virtual": SoundBank("Virtual Bank", SCRIPTS / "Prepare-VirtualBankGeneratedLibrary.py",
                         ("vsc55.dat", "vsc88.dat", "vsc88pro.dat", "VSC.vxd"), 6, 17,
                         direct_options=("--vsc55", "--vsc88", "--vsc88pro", "--driver")),
}


def read_json(path):
    return json.loads(path.read_bytes())


def scan(directory, save_note, projector, requested_banks=None, *, programs_only=False, note_directory=None,
         write_note=True, requirements_only=False):
    roster = read_json(ROOT / "config/owner-media-inputs-v1.json")
    if roster["schema"] != 1:
        raise ValueError("Unsupported owner input roster")
    entries = [entry for entry in roster["files"] if entry["placement"].casefold() == "gm16.dls"]
    if len(entries) != 1:
        raise ValueError("The exact General MIDI input is missing from the setup roster")
    capabilities = {}
    if projector is not None and projector.is_file() and not programs_only:
        capabilities = json.loads(child([str(projector), "--setup-capabilities"], 30).stdout)
    groups = {}
    for bank_id, bank in BANKS.items():
        available = capabilities.get(bank_id) is True and bank.preparer.is_file()
        if available and bank_id == "mt32" and capabilities.get("mt32Full") is True:
            available = (ROOT / "config/la-tones-full-v2.json").is_file()
        if available and bank_id == "canvas" and "canvasFull" in capabilities:
            available = all(part.is_file() for part in
                            (CANVAS_FULL_PREPARER, CANVAS_FULL_PLANNER, CANVAS_FULL_ROSTER))
        if available and bank_id == "virtual" and "virtualFull" in capabilities:
            available = (capabilities["virtualFull"] == VIRTUAL_FULL_PROJECTION["platform"]
                         and capabilities.get("virtualDriverTables") is True
                         and capabilities.get("virtualDriverSystemTables") is True
                         and all(part.is_file() for part in
                                 (VIRTUAL_FULL_PREPARER, VIRTUAL_FULL_FITTER, VIRTUAL_FULL_ROSTER,
                                  VIRTUAL_TABLE_PROJECTOR)))
        group = [item for item in roster["files"] if item["placement"] in bank.placements] if available else []
        if available and len(group) != len(bank.placements):
            raise ValueError(f"The exact {bank.label} inputs are missing from the setup roster")
        groups[bank_id] = group
    scanned = {bank_id: group for bank_id, group in groups.items()
               if requested_banks is None or bank_id in requested_banks}
    requested = entries + [item for group in scanned.values() for item in group]
    if programs_only:
        discovery = ({}, set())
        entry, optional = dict(entries[0], status="Not checked"), []
    elif requirements_only:
        discovery = ({}, set())
        entry, *optional = [dict(item, status="Not checked") for item in requested]
    else:
        discovery = CHECK["find_inputs"](requested, directory)
        entry, *optional = CHECK["inspect_inputs"](requested, directory, None, discovery=discovery)
    optional_by_placement = {item["placement"]: item for item in optional}
    source = discovery[0].get(entry["sha256"])
    version = read_json(ROOT / "config/version.json")["product_version"]
    adjacent = (note_directory if note_directory is not None else directory) / CHECK["NOTE_NAME"]
    template = (ROOT / "docs/installer-missing-files.txt.in").read_text(encoding="utf-8")
    missing = [] if programs_only or requirements_only else [item for item in [entry, *optional] if item["status"] != "Found"]
    note = CHECK["missing_note"](template, version, missing) if missing else ""
    path = adjacent
    status = "skipped" if programs_only or requirements_only or not write_note else CHECK["write_note"](path, note)
    if save_note is not None and status != "skipped":
        if not note:
            CHECK["write_note"](save_note, "")
        elif status == "save_required":
            path = save_note.absolute()
            status = CHECK["write_note"](path, note)
    note_path = str(path) if status == "saved" else None
    note_text = note if note and status == "save_required" else None
    report = {
        "version": version, "input": entry,
        "status": "skipped" if programs_only else ("found" if source is not None else "needs_media"),
        "notePath": note_path, "noteText": note_text,
    }
    sidecars = {}
    for bank_id, group in groups.items():
        inputs = [optional_by_placement[item["placement"]] for item in scanned.get(bank_id, ())]
        missing = any(item["status"] != "Found" for item in inputs)
        status = "unavailable"
        if inputs:
            status = "not_checked" if requirements_only else "needs_media" if missing else "found"
        elif group:
            status = "not_checked"
        report[bank_id] = {
            "status": status,
            "inputs": inputs, "notePath": note_path if missing else None,
            "noteText": note_text if missing else None,
            "sounds": BANKS[bank_id].patches,
        }
        if bank_id == "canvas" and group and "canvasFull" in capabilities:
            report[bank_id]["sounds"] = CANVAS_FULL_PATCH_COUNT
        if bank_id == "mt32" and group and capabilities.get("mt32Full") is True:
            report[bank_id]["sounds"] = LA_TONES_FULL_PATCH_COUNT
        if bank_id == "virtual":
            report[bank_id]["sounds"] = (VIRTUAL_FULL_PATCH_COUNT if group and "virtualFull" in capabilities
                                         else BANKS[bank_id].patches)
        sidecars[bank_id] = [(item, discovery[0][item["sha256"]]) for item in inputs if item["status"] == "Found"]
    return source, sidecars, report


@contextmanager
def preparing(root):
    root.mkdir(parents=True, exist_ok=True)
    with (root / ".qnd-setup.lock").open("a+b") as lock:
        lock.seek(0)
        try:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as error:
            raise OSError("Another setup is using this folder. Retry after it finishes.") from error
        yield


def atomic_text(path, content):
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".qnd-setup-", delete=False) as stream:
            temporary = Path(stream.name)
            stream.write((content + "\n").encode("utf-8"))
        temporary.replace(path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def child(command, timeout):
    return subprocess.run(command, capture_output=True, text=True, encoding="utf-8", timeout=timeout, check=True)


def verify_native_library(cache, selected, projector, canvas_projection=None, virtual_projection=None):
    counts = {bank_id: BANKS[bank_id].patches for bank_id in selected}
    if canvas_projection is not None:
        counts["canvas"] = CANVAS_FULL_PATCH_COUNT
    if virtual_projection is not None:
        counts["virtual"] = VIRTUAL_FULL_PATCH_COUNT
    if "mt32" in counts and read_json(cache / "sample-ledger.json").get("mt32PatchesSha256") == LA_TONES_FULL_METADATA:
        counts["mt32"] = LA_TONES_FULL_PATCH_COUNT
    expected = 235 + sum(counts.values())
    try:
        child([str(projector), "--verify-setup-library", str(cache), str(expected)], 60)
    except subprocess.CalledProcessError as error:
        raise ValueError("The prepared sound library did not pass verification. Run setup again.") from error


def guard_retained_virtual_library(profile, projector, supply_driver_tables=None):
    """Preserve a playable older Virtual Bank selection before replacing program files."""
    marker = profile / "generated-media-root.txt"
    if not marker.is_file():
        return
    if not projector.is_file():
        raise ValueError("Use the complete Setup package to check the selected sound library.")

    def requires_tables():
        result = json.loads(child([str(projector), "--check-retained-virtual-library", str(marker)], 60).stdout)
        required = result.get("virtualDriverTablesRequired") if isinstance(result, dict) else None
        if not isinstance(required, bool):
            raise ValueError("Setup could not verify the selected library. Use the matching Setup package.")
        return required

    if not requires_tables():
        return
    if supply_driver_tables is not None and supply_driver_tables() and not requires_tables():
        return
    raise ValueError("This Virtual Bank library needs its driver tables. Enable library preparation and select "
                     "Virtual Bank. Setup kept the existing installation.")


def virtual_table_file(cache, name):
    bank = cache / "virtual"
    if bank.resolve(strict=True) != bank:
        raise ValueError("The prepared Virtual Bank redirects to another folder.")
    return bank / name


def verify_virtual_tables(sidecar, identity, size):
    if (sidecar.is_symlink() or not sidecar.is_file() or sidecar.stat().st_size != size
            or CHECK["digest"](sidecar) != identity):
        raise ValueError("Virtual Bank driver tables did not pass verification. Run setup again.")


def prepare_virtual_table_file(sidecar, identity, size, load_payload):
    if not os.path.lexists(sidecar):
        payload = load_payload()
        if len(payload) != size or hashlib.sha256(payload).hexdigest() != identity:
            raise ValueError("Virtual Bank driver tables did not pass verification. Run setup again.")
        temporary = None
        try:
            with tempfile.NamedTemporaryFile(dir=sidecar.parent, prefix=".qnd-voice-tables-",
                                             delete=False) as stream:
                temporary = Path(stream.name)
                stream.write(payload)
            # Publish a complete file without replacing a concurrently supplied one.
            if os.name == "nt":
                temporary.rename(sidecar)
            else:
                os.link(temporary, sidecar)
        except FileExistsError:
            pass
        finally:
            if temporary is not None:
                temporary.unlink(missing_ok=True)
    verify_virtual_tables(sidecar, identity, size)


def prepare_virtual_tables(cache, driver, tool, include_system):
    prepare_virtual_table_file(virtual_table_file(cache, VOICE_TABLE_FILE),
                               tool["SIDECAR_SHA256"], tool["SIDECAR_BYTES"],
                               lambda: tool["project_driver_tables"](driver))
    if include_system:
        prepare_virtual_table_file(virtual_table_file(cache, SYSTEM_TABLE_FILE),
                                   tool["SYSTEM_SHA256"], tool["SYSTEM_BYTES"],
                                   lambda: tool["project_system_tables"](driver))


def verify_combined(cache, selected, projector, provenance=None, *, check_native=True, canvas_projection=None,
                    virtual_projection=None):
    parent = read_json(cache / "sample-ledger.json")
    for bank_id in BANKS:
        key = bank_id + "PatchesSha256"
        if bank_id in selected:
            if parent.get(key) != CHECK["digest"](cache / bank_id / "patch-metadata.json"):
                raise ValueError(f"The selected {BANKS[bank_id].label} map differs from the library ledger")
        elif key in parent:
            raise ValueError(f"The library unexpectedly includes {BANKS[bank_id].label}")
    summaries = {}
    for bank_id in selected:
        bank = BANKS[bank_id]
        folder = cache / bank_id
        ledger_hash = CHECK["digest"](folder / "sample-ledger.json")
        if (folder / "setup-ledger.sha256").read_text(encoding="utf-8").strip() != ledger_hash:
            raise ValueError(f"Setup found an edited {bank.label} library. Choose a new library folder to regenerate.")
        report = read_json(folder / "preparation-receipt.json")
        summary = report["summary"]
        full_canvas = bank_id == "canvas" and canvas_projection is not None
        full_virtual = bank_id == "virtual" and virtual_projection is not None
        patches, waves = bank.patches, bank.waves
        if full_canvas:
            patches, waves = CANVAS_FULL_PATCH_COUNT, CANVAS_FULL_WAVE_COUNT
        if full_virtual:
            patches, waves = VIRTUAL_FULL_PATCH_COUNT, VIRTUAL_FULL_WAVE_COUNT
        if bank_id == "mu10":
            metadata = parent["mu10PatchesSha256"]
            if metadata not in MU10_OBOE_MAPS:
                raise ValueError("The Experimental Oboe patch map differs from its verified projection.")
            controls, zones, waves = MU10_OBOE_MAPS[metadata]
            if (summary.get("patchesSha256") != metadata or summary.get("zones") != zones
                    or summary.get("controlsSha256") != controls
                    or CHECK["digest"](folder / "mu10-controls.bin") != controls):
                raise ValueError("The Experimental Oboe controls differ from its verified projection.")
        if bank_id == "mt32" and parent["mt32PatchesSha256"] == LA_TONES_FULL_METADATA:
            patches, waves = LA_TONES_FULL_PATCH_COUNT, LA_TONES_FULL_WAVE_COUNT
        if summary["ledgerSha256"] != ledger_hash or summary["waves"] != waves or summary["patches"] != patches:
            raise ValueError(f"The {bank.label} preparation receipt does not match the library")
        if full_canvas and (
            parent["canvasPatchesSha256"] != canvas_projection["metadataSha256"]
            or summary["family"] != "canvas-full-v2"
            or summary["planSha256"] != canvas_projection["planSha256"]
            or summary["patchMetadataSha256"] != canvas_projection["metadataSha256"]
            or summary["canvasFullControlsSha256"] != canvas_projection["controlsSha256"]
            or CHECK["digest"](folder / "canvas-full-controls.bin") != canvas_projection["controlsSha256"]
        ):
            raise ValueError("The full Canvas library differs from its verified projection.")
        if full_virtual and (
            parent["virtualPatchesSha256"] != virtual_projection["metadataSha256"]
            or summary["family"] != "virtual-bank-full-v2"
            or summary["mapSha256"] != virtual_projection["mapSha256"]
            or summary["patchMetadataSha256"] != virtual_projection["metadataSha256"]
            or summary["virtualControlsSha256"] != virtual_projection["controlsSha256"]
            or CHECK["digest"](folder / "virtual-controls.bin") != virtual_projection["controlsSha256"]
        ):
            raise ValueError("The full Virtual Bank library differs from its verified projection.")
        if provenance is not None:
            if full_canvas or full_virtual:
                retained_ids = {wave["id"] for wave in report["waves"]}
                asset_ids = {asset["id"] for asset in read_json(folder / "sample-ledger.json")["assets"]}
                if retained_ids != asset_ids or len(report["waves"]) != waves or len(asset_ids) != waves:
                    raise ValueError(f"The retained {bank.label} waveform roster differs from the library.")
            for wave in report["waves"]:
                retained = wave["workingPcm"]
                name = retained["file"]
                if name != wave["id"] + ".npy" or Path(name).name != name:
                    raise ValueError(f"Invalid {bank.label} provenance reference")
                if CHECK["digest"](provenance / bank_id / name) != retained["sha256"]:
                    raise ValueError(f"A retained {bank.label} waveform does not match its receipt")
        summaries[bank_id] = summary
    if check_native:
        verify_native_library(cache, selected, projector, canvas_projection, virtual_projection)
    return summaries


def cache_name(family, recipe):
    identity = hashlib.sha256(json.dumps(recipe, sort_keys=True).encode("ascii")).hexdigest()[:16]
    return f"{family}-{recipe['mode']}-{recipe['fit']}-{identity}"


def write_media_receipt(cache, entry, selected, recipe, *, generated_banks=()):
    def source_identity(item, retained):
        return {"filename": item["filename"], "sourceRole": item["placement"],
                "bytes": item["bytes"], "sha256": item["sha256"], "requiredForPlayback": retained}

    def bank_receipt(bank_id, label, inputs):
        prefix = Path(bank_id) if bank_id != "gm98" else Path()
        outputs = []
        for name in ("sample-ledger.json", "patch-metadata.json", "preparation-receipt.json"):
            path = prefix / name
            outputs.append({"file": path.as_posix(), "sha256": CHECK["digest"](cache / path)})
        return {"bank": bank_id, "label": label, "inputs": inputs, "descriptors": outputs}

    banks = [bank_receipt("gm98", "General MIDI", [source_identity(entry, False)])]
    for bank_id, inputs in selected.items():
        bank = BANKS[bank_id]
        identities = [source_identity(item, item["filename"] in bank.copy_controls) for item, _ in inputs]
        banks.append(bank_receipt(bank_id, bank.label, identities))
    receipt = {"schema": 1, "package": cache.name, "mode": recipe["mode"],
               "fit": recipe["fit"], "seed": recipe["seed"], "banks": banks}
    receipt["description"] = ", ".join(bank["label"] for bank in banks)
    if generated_banks:
        receipt["generation"] = {
            "setupVersion": read_json(ROOT / "config/version.json")["product_version"],
            "banks": list(generated_banks),
            "numericCoreSha256": recipe["numericCore"],
            "noiseGenerator": {
                "library": "NumPy", "version": recipe["numpy"],
                "bitGenerator": "PCG64", "seedSequence": "SeedSequence", "distribution": "normal",
            },
        }
    for key in ("canvasProjection", "virtualProjection", "mu10PatchesSha256", "audioWarhol"):
        if key in recipe:
            receipt[key] = recipe[key]
    atomic_text(cache / "library-receipt.json", json.dumps(receipt, indent=2))


def preparation_paths(library_parent, provenance_parent):
    root = library_parent.resolve()
    provenance = provenance_parent.resolve() if provenance_parent else None
    if provenance is not None and (root.is_relative_to(provenance) or provenance.is_relative_to(root)):
        raise ValueError("Choose a separate folder for working waveforms, or turn off Keep working waveforms.")
    return root, provenance


def reusable_la_tones_parent(media, selected, projector, canvas_projection, virtual_projection, seed):
    if media is None or set(selected) != {key for key in BANKS if key in media}:
        return None
    cache = Path(media["cache"])
    parent = read_json(cache / "sample-ledger.json")
    previous_virtual = (VIRTUAL_FULL_PROJECTION
                        if parent.get("virtualPatchesSha256") == VIRTUAL_FULL_PROJECTION["metadataSha256"] else None)
    receipt = read_json(cache / "library-receipt.json")
    if ("audioWarhol" in receipt or receipt.get("seed") != seed
            or parent.get("mt32PatchesSha256") != LA_TONES_FACTORY_METADATA
            or media.get("canvasProjection") != canvas_projection or previous_virtual != virtual_projection):
        return None
    try:
        verify_prepared(media, projector, verify_native=True)
    except (OSError, ValueError, KeyError, TypeError):
        return None
    return cache


def copy_la_tones_parent(previous, stage, retained_banks):
    # Copy the prepared library into an isolated transaction. In particular,
    # editing a ledger or waveform in one library must not alter the other.
    controls = {
        "": ("gm98-controls.dls",),
        "sc55": SC55_CONTROLS,
        "mu10": ("mu10-controls.bin",),
        "canvas": ("canvas-full-controls.bin", "canvas-controls.bin"),
        "virtual": ("virtual-controls.bin", VOICE_TABLE_FILE, SYSTEM_TABLE_FILE),
    }
    descriptors = ("patch-metadata.json", "preparation-receipt.json", "sample-ledger.json")
    for bank_id in ("", *retained_banks):
        original, target = previous / bank_id, stage / bank_id
        names = [*descriptors, *(name for name in controls[bank_id] if (original / name).is_file())]
        if bank_id:
            names.append("setup-ledger.sha256")
        names.extend(item["path"] for item in read_json(original / "sample-ledger.json")["assets"])
        for name in names:
            path = original / name
            if not path.is_relative_to(original) or path.resolve(strict=True) != path:
                raise ValueError("A file in the previous library redirects outside its declared path.")
            output = target / name
            output.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, output)
    return read_json(stage / "preparation-receipt.json")["summary"]


def check_preparation_space(path, minimum_free_bytes, canvas_projection, virtual_projection):
    existing = next(parent for parent in (path, *path.parents) if parent.is_dir())
    reserve = ((700 if canvas_projection else 350) + (150 if virtual_projection else 0)) * 1024 * 1024
    if shutil.disk_usage(existing).free < minimum_free_bytes + reserve:
        raise OSError(errno.ENOSPC, "Insufficient free space for combined sound preparation")


def prepare(source, entry, args, selected, projector, previous_wrapper_hashes=(), report_phase=None, previous_media=None,
            *, validate_only=False):
    import numpy

    audio_warhol = recipe_from_args(args)
    root, provenance = preparation_paths(args.library_parent, args.provenance_parent)
    recipe = {
        "source": entry["sha256"], "mode": args.mode, "fit": args.fit,
        "seed": synthesis_seed(args.seed),
        "provenance": provenance is not None, "python": platform.python_version(), "numpy": numpy.__version__,
        "numericCore": CHECK["digest"](Path(numpy.core._multiarray_umath.__file__)),
        "tools": [tool_digest(part, audio_warhol) for part in
                  (PREPARER, SCRIPTS / "Gm98NoiseFit.py", SCRIPTS / "Project-Gm98GeneratedControls.py")],
    }
    if audio_warhol is not None:
        recipe["audioWarhol"] = audio_warhol
        recipe["tools"].extend(CHECK["digest"](SCRIPTS / name) for name in
                               ("AudioWarhol.py", "AudioWarholPreparation.py"))
    previous_recipes = []
    virtual_tool = None
    virtual_system = False
    virtual_projection = None
    canvas_plan = None
    canvas_projection = None
    capabilities = (json.loads(child([str(projector), "--setup-capabilities"], 30).stdout)
                    if {"virtual", "canvas", "mt32"} & selected.keys() else {})
    complete_la = "mt32" in selected and capabilities.get("mt32Full") is True
    if complete_la:
        recipe["laTonesMetadataSha256"] = LA_TONES_FULL_METADATA
    if "canvas" in selected and "canvasFull" in capabilities:
        canvas_tool = runpy.run_path(str(CANVAS_FULL_PLANNER))
        roster = canvas_tool["load_roster"](CANVAS_FULL_ROSTER)
        canvas_platform = capabilities["canvasFull"]
        pins = canvas_tool["projection_pins"](roster, canvas_platform)
        plan = canvas_tool["build_plan"](roster, args.fit, recipe["seed"], exports=(args.mode,),
                                         projection_platform=canvas_platform)
        canvas_plan = canvas_tool["encode_plan"](plan)
        canvas_projection = {"platform": canvas_platform, **pins,
                             "planSha256": hashlib.sha256(canvas_plan).hexdigest()}
        recipe["canvasProjection"] = canvas_projection
    if "virtual" in selected:
        if "virtualFull" in capabilities:
            if (capabilities["virtualFull"] != VIRTUAL_FULL_PROJECTION["platform"]
                    or capabilities.get("virtualDriverTables") is not True
                    or capabilities.get("virtualDriverSystemTables") is not True
                    or CHECK["digest"](VIRTUAL_FULL_ROSTER) != VIRTUAL_FULL_PROJECTION["mapSha256"]):
                raise ValueError("The full Virtual Bank projection differs from the verified Setup package.")
            virtual_projection = VIRTUAL_FULL_PROJECTION.copy()
            recipe["virtualProjection"] = virtual_projection
        if capabilities.get("virtualDriverTables") is True:
            virtual_tool = runpy.run_path(str(VIRTUAL_TABLE_PROJECTOR))
            virtual_system = capabilities.get("virtualDriverSystemTables") is True
            virtual_driver, = (path for item, path in selected["virtual"] if item["placement"] == "VSC.vxd")
    if selected:
        recipe["optionalInputs"] = {
            bank_id: {item["filename"]: item["sha256"] for item, _ in inputs}
            for bank_id, inputs in selected.items()
        }
        if "mu10" in selected:
            recipe["mu10PatchesSha256"] = MU10_OBOE_FULL_METADATA
        tools = [*recipe["tools"], CHECK["digest"](projector)]
        preparers = {bank_id: BANKS[bank_id].preparer for bank_id in selected}
        if canvas_projection:
            preparers["canvas"] = CANVAS_FULL_PREPARER
        if virtual_projection:
            preparers["virtual"] = VIRTUAL_FULL_PREPARER
        bank_tools = [tool_digest(preparer, audio_warhol) for preparer in preparers.values()]
        if canvas_projection:
            bank_tools.extend(tool_digest(part, audio_warhol) for part in (
                CANVAS_FULL_PLANNER, CANVAS_FULL_ROSTER, SCRIPTS / "Plan-CanvasWaveFits.py",
                SCRIPTS / "CanvasFullNoiseFit.py", SCRIPTS / "CanvasNoiseFit.py", BANKS["canvas"].preparer))
        elif "canvas" in selected:
            bank_tools.extend(tool_digest(part, audio_warhol) for part in (
                SCRIPTS / "CanvasNoiseFit.py", ROOT / "config/canvas-factory-v1.json"))
        if virtual_projection:
            bank_tools.extend(tool_digest(part, audio_warhol) for part in
                              (VIRTUAL_FULL_FITTER, VIRTUAL_FULL_ROSTER, BANKS["virtual"].preparer))
        elif "virtual" in selected:
            bank_tools.append(CHECK["digest"](ROOT / "config/virtual-bank-factory-v1.json"))
        recipe["tools"] = [*tools, PREPARED_LIBRARY_RECIPE_REVISION, *bank_tools]
        previous_recipes = [
            {**recipe, "tools": [*tools, wrapper_hash, *bank_tools]}
            for wrapper_hash in (PREVIOUS_MEDIA_WRAPPER, *previous_wrapper_hashes)
        ]
        if virtual_tool is not None:
            if not virtual_projection:
                # Keep fitting and ledger identities stable when upgrading a known legacy cache.
                virtual_index = tuple(selected).index("virtual")
                for prior_projector in PREVIOUS_VIRTUAL_PROJECTORS:
                    prior_tools = bank_tools.copy()
                    prior_tools[virtual_index] = PREVIOUS_VIRTUAL_PREPARER
                    previous_recipes.append({
                        **recipe, "tools": [*tools[:-1], prior_projector, PREVIOUS_MEDIA_WRAPPER, *prior_tools],
                    })
                if virtual_system:
                    previous_recipes.append({
                        **recipe,
                        "tools": [*tools[:-1], PREVIOUS_VOICE_PROJECTOR, PREVIOUS_VOICE_MEDIA_WRAPPER, *bank_tools],
                        "virtualDriverTablesTool": PREVIOUS_VOICE_TABLE_TOOL,
                    })
            recipe["virtualDriverTablesTool"] = CHECK["digest"](VIRTUAL_TABLE_PROJECTOR)
            if virtual_system:
                recipe["virtualDriverSystemTables"] = virtual_tool["SYSTEM_SHA256"]
        # The registration and discovery changes do not affect prepared bytes.
        previous_recipes.insert(0, {
            **recipe, "tools": [*tools, PREVIOUS_REGISTRATION_WRAPPER, *bank_tools],
        })
        if canvas_projection or virtual_projection:
            previous_recipes.clear()
            if (canvas_projection and canvas_projection["platform"] == "windows-x64" and virtual_projection
                    and set(selected) == set(BANKS) and args.fit == "0.999" and provenance is None):
                # Only replace the projector hash. Input, fit, projection and tool pins still name the cache.
                prior_projector = PREVIOUS_FULL_LIBRARY_PROJECTORS[args.mode]
                previous_recipes.append({
                    **recipe, "tools": [*tools[:-1], prior_projector, PREPARED_LIBRARY_RECIPE_REVISION, *bank_tools],
                })
    if audio_warhol is not None:
        previous_recipes.clear()
    family = "-".join(("GM98", *(bank_id.upper() for bank_id in selected)))
    if audio_warhol is not None:
        family += "-AudioWarhol"
    name = cache_name(family, recipe)
    cache = root / name
    retained = provenance / name if provenance is not None else None
    options = ["--mode", args.mode, "--fit", args.fit, "--seed", str(recipe["seed"]),
               "--minimum-free-bytes", str(args.minimum_free_bytes), *recipe_options(audio_warhol)]

    def fit_bank(script, inputs, destination, working, extra=()):
        command = [sys.executable, "-B", "-X", "utf8", str(script), *map(str, inputs), str(destination),
                   *options, *extra]
        if working is not None:
            command.extend(("--provenance-dir", str(working)))
        return json.loads(child(command, 240).stdout)

    with (nullcontext() if validate_only else preparing(root)):
        revisions = []
        for candidate in root.glob(name + "-r*"):
            suffix = candidate.name.removeprefix(name + "-r")
            if suffix.isascii() and suffix.isdecimal() and suffix == str(int(suffix)):
                revisions.append(int(suffix))
        if revisions:
            cache = root / f"{name}-r{max(revisions)}"
            retained = provenance / cache.name if provenance is not None else None
        for previous_recipe in previous_recipes:
            if os.path.lexists(cache):
                break
            previous_name = cache_name(family, previous_recipe)
            previous_cache = root / previous_name
            if os.path.lexists(previous_cache):
                cache = previous_cache
                retained = provenance / previous_name if provenance is not None else None
        if getattr(args, "fresh_copy", False) and (os.path.lexists(cache) or
                                                    (retained is not None and os.path.lexists(retained))):
            revision = max(revisions, default=1) + 1
            while provenance is not None and os.path.lexists(provenance / f"{name}-r{revision}"):
                revision += 1
            cache = root / f"{name}-r{revision}"
            retained = provenance / cache.name if provenance is not None else None
        reused = os.path.lexists(cache)
        previous = None
        banks_to_prepare = tuple(selected)
        if (complete_la and audio_warhol is None and not reused and retained is None
                and not getattr(args, "fresh_copy", False)):
            previous = reusable_la_tones_parent(previous_media, selected, projector, canvas_projection,
                                               virtual_projection, recipe["seed"])
            if previous is not None:
                previous_oboe = read_json(previous / "sample-ledger.json").get("mu10PatchesSha256")
                banks_to_prepare = tuple(key for key in selected
                                         if key == "mt32" or (key == "mu10"
                                                              and previous_oboe != MU10_OBOE_FULL_METADATA))
        if report_phase:
            report_phase("verify-library" if reused else "prepare-library")
        marker = cache / "setup-ledger.sha256"
        ledger = cache / "sample-ledger.json"
        if reused and (cache.resolve() != cache or (retained is not None and retained.resolve() != retained)):
            raise ValueError("The existing library or its provenance redirects to another path.")
        if reused and (not marker.is_file() or not ledger.is_file()
                       or marker.read_text(encoding="utf-8").strip() != CHECK["digest"](ledger)):
            raise ValueError("Setup found an edited or incomplete library. Prepare a fresh copy or choose another Assets folder.")
        if validate_only:
            if selected and not reused:
                check_preparation_space(root, args.minimum_free_bytes, canvas_projection, virtual_projection)
            return {"status": "ready", "reusesLibrary": reused}
        if not selected:
            gm = fit_bank(PREPARER, [source], cache, retained)
            if not reused:
                atomic_text(marker, CHECK["digest"](ledger))
            summaries = {}
        elif reused:
            gm = fit_bank(PREPARER, [source], cache, retained / "gm98" if retained is not None else None)
            summaries = verify_combined(cache, selected, projector, retained,
                check_native=virtual_tool is None, canvas_projection=canvas_projection,
                virtual_projection=virtual_projection)
            if virtual_tool is not None:
                prepare_virtual_tables(cache, virtual_driver, virtual_tool, virtual_system)
                verify_native_library(cache, selected, projector, canvas_projection, virtual_projection)
        else:
            check_preparation_space(root, args.minimum_free_bytes, canvas_projection, virtual_projection)
            if retained is not None:
                if retained.exists():
                    raise ValueError("Choose a new provenance folder to regenerate the selected banks")
                provenance.mkdir(parents=True, exist_ok=True)
            working = (Path(tempfile.mkdtemp(prefix=name + ".incoming-", dir=provenance))
                       if provenance is not None else None)
            transaction = Path(tempfile.mkdtemp(prefix=name + ".incoming-", dir=root))
            stage = transaction / "library"
            try:
                retained_banks = tuple(key for key in selected if key not in banks_to_prepare)
                gm = (copy_la_tones_parent(previous, stage, retained_banks) if previous is not None else
                      fit_bank(PREPARER, [source], stage, working / "gm98" if working is not None else None))
                draft_ledger = stage / ledger.name
                declared = read_json(draft_ledger)
                for bank_id in banks_to_prepare:
                    inputs = selected[bank_id]
                    bank = BANKS[bank_id]
                    folder = stage / bank_id
                    bank_provenance = working / bank_id if working is not None else None
                    try:
                        if bank.direct_options:
                            originals = {item["placement"]: original for item, original in inputs}
                            paths = [part for option, placement in zip(bank.direct_options, bank.placements, strict=True)
                                     for part in (option, str(originals[placement]))]
                            if bank_id == "canvas" and canvas_projection:
                                plan_path = transaction / "canvas-fit-plan.json"
                                plan_path.write_bytes(canvas_plan)
                                command = [
                                    sys.executable, "-B", "-X", "utf8", str(CANVAS_FULL_PREPARER),
                                    str(projector), str(source.parent), str(plan_path), str(folder),
                                    "--projection-sha256", CHECK["digest"](projector),
                                    "--plan-sha256", canvas_projection["planSha256"],
                                    "--metadata-sha256", canvas_projection["metadataSha256"],
                                    "--controls-sha256", canvas_projection["controlsSha256"],
                                    "--mode", args.mode, "--minimum-free-bytes", str(args.minimum_free_bytes),
                                    *paths, *recipe_options(audio_warhol),
                                ]
                                if bank_provenance is not None:
                                    command.extend(("--provenance-dir", str(bank_provenance)))
                                child(command, CANVAS_FULL_TIMEOUT)
                                plan_path.unlink()
                                (stage / ".canvas.prepare.lock").unlink(missing_ok=True)
                                if bank_provenance is not None:
                                    (bank_provenance.parent / ".canvas.prepare.lock").unlink(missing_ok=True)
                            elif bank_id == "virtual" and virtual_projection:
                                fit_bank(VIRTUAL_FULL_PREPARER, [projector, source.parent], folder, bank_provenance,
                                         [*paths, "--projection-sha256", CHECK["digest"](projector),
                                          "--map-sha256", virtual_projection["mapSha256"],
                                          "--controls-sha256", virtual_projection["controlsSha256"]])
                            else:
                                fit_bank(bank.preparer, [projector, source.parent], folder, bank_provenance, paths)
                        else:
                            with tempfile.TemporaryDirectory(prefix="owner-inputs-", dir=transaction) as directory:
                                originals = Path(directory)
                                for item, original in inputs:
                                    target = originals / item["filename"]
                                    shutil.copyfile(original, target)
                                    if not CHECK["exact_file"](target, item):
                                        raise ValueError(f'{item["filename"]} changed during setup')
                                full_option = ("--full-bank",) if bank_id == "mt32" and complete_la else ()
                                fit_bank(bank.preparer, [projector, originals], folder, bank_provenance, full_option)
                                for control in bank.copy_controls:
                                    shutil.copyfile(originals / control, folder / control)
                    except subprocess.CalledProcessError as error:
                        raise ValueError(f"Could not prepare {bank.label}. Scan the source folder again.") from error
                    declared[bank_id + "PatchesSha256"] = CHECK["digest"](folder / "patch-metadata.json")
                    atomic_text(folder / marker.name, CHECK["digest"](folder / ledger.name))
                atomic_text(draft_ledger, json.dumps(declared, indent=2))
                if virtual_tool is not None:
                    prepare_virtual_tables(stage, virtual_driver, virtual_tool, virtual_system)
                if report_phase:
                    report_phase("verify-library")
                summaries = verify_combined(stage, selected, projector, working,
                                            canvas_projection=canvas_projection, virtual_projection=virtual_projection)
                atomic_text(stage / marker.name, CHECK["digest"](draft_ledger))
                if working is not None:
                    working.rename(retained)
                stage.rename(cache)
                transaction.rmdir()
            except Exception as error:
                failure = {"error": str(error)}
                if isinstance(error.__cause__, subprocess.CalledProcessError):
                    detail = error.__cause__.stderr.strip().splitlines()
                    if detail:
                        failure["toolError"] = detail[-1]
                atomic_text(transaction / "preparation-failure.json", json.dumps(failure))
                raise
        ledger_hash = CHECK["digest"](ledger)
        if not (cache / "library-receipt.json").is_file():
            generated_banks = ()
            if not reused:
                generated_banks = banks_to_prepare if previous is not None else ("gm98", *banks_to_prepare)
            write_media_receipt(cache, entry, selected, recipe, generated_banks=generated_banks)
    return {"cache": str(cache), "reused": reused, "mode": args.mode, "fit": args.fit, "seed": recipe["seed"],
            **({"audioWarhol": audio_warhol} if audio_warhol is not None else {}),
            **({"reusedOtherBanksFrom": str(previous)} if previous is not None else {}),
            "ledgerSha256": ledger_hash, "summary": gm,
            **({"canvasProjection": canvas_projection} if canvas_projection else {}),
            **({"virtualProjection": virtual_projection} if virtual_projection else {}),
            **({"virtualDriverTablesSha256": virtual_tool["SIDECAR_SHA256"]} if virtual_tool is not None else {}),
            **({"virtualDriverSystemTablesSha256": virtual_tool["SYSTEM_SHA256"]} if virtual_system else {}),
            **{bank_id: summaries.get(bank_id) for bank_id in BANKS}}


def verify_prepared(media, projector, *, verify_native=False):
    cache = Path(media["cache"])
    if CHECK["digest"](cache / "sample-ledger.json") != media["ledgerSha256"]:
        raise ValueError("The prepared library changed. The previous selection was kept.")
    selected = [bank_id for bank_id in BANKS if media.get(bank_id) is not None]
    canvas_projection = media.get("canvasProjection")
    virtual_projection = media.get("virtualProjection")
    if ("virtual" in selected and virtual_projection is None
            and CHECK["digest"](cache / "virtual" / "patch-metadata.json")
            == VIRTUAL_FULL_PROJECTION["metadataSha256"]):
        # The Library Manager can reconstruct this identity from the sealed child.
        virtual_projection = VIRTUAL_FULL_PROJECTION
    if virtual_projection is not None and (
            "virtual" not in selected or virtual_projection != VIRTUAL_FULL_PROJECTION):
        raise ValueError("The full Virtual Bank preparation identity differs.")
    if canvas_projection is not None:
        if "canvas" not in selected:
            raise ValueError("The full Canvas preparation is missing its library.")
        canvas_tool = runpy.run_path(str(CANVAS_FULL_PLANNER))
        roster = canvas_tool["load_roster"](CANVAS_FULL_ROSTER)
        pins = canvas_tool["projection_pins"](roster, canvas_projection["platform"])
        if any(canvas_projection.get(key) != value for key, value in pins.items()):
            raise ValueError("The full Canvas preparation identity differs.")
    for bank_id in selected:
        if CHECK["digest"](cache / bank_id / "sample-ledger.json") != media[bank_id]["ledgerSha256"]:
            raise ValueError(f"The {BANKS[bank_id].label} library changed. The previous selection was kept.")
    if virtual_projection is not None or "virtualDriverTablesSha256" in media:
        virtual_tool = runpy.run_path(str(VIRTUAL_TABLE_PROJECTOR))
        tables = ((VOICE_TABLE_FILE, "SIDECAR", "virtualDriverTablesSha256"),
                  (SYSTEM_TABLE_FILE, "SYSTEM", "virtualDriverSystemTablesSha256"))
        for filename, prefix, field in tables:
            if virtual_projection is None and field not in media:
                continue
            identity = virtual_tool[prefix + "_SHA256"]
            if "virtual" not in selected or media.get(field, identity) != identity:
                raise ValueError("The Virtual Bank preparation identity differs.")
            verify_virtual_tables(virtual_table_file(cache, filename), identity, virtual_tool[prefix + "_BYTES"])
    if selected:
        verify_combined(cache, selected, projector, canvas_projection=canvas_projection,
                        virtual_projection=virtual_projection)
    elif verify_native:
        verify_native_library(cache, selected, projector)


def select_prepared(root, cache):
    """Publish a verified selection while the caller holds the profile lock."""
    registration = root / "generated-media-root.txt"
    if (not registration.is_file() or registration.is_symlink()
            or registration.read_bytes().strip() != str(cache).encode("utf-8")):
        atomic_text(registration, str(cache))
    return registration


def register_prepared(root, media, projector, *, verify_native=False):
    verify_prepared(media, projector, verify_native=verify_native)
    return select_prepared(root, Path(media["cache"]))
