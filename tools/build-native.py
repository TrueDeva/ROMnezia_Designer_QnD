#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Rebuild the Windows x64 QnD 1.0.1 native targets from the release source tree."""

import argparse
from hashlib import file_digest
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys


SOURCE = Path(__file__).resolve().parents[1]
MANUAL = SOURCE / "docs/manual/ROMnezia-QnD-1.0-User-Manual.pdf"
RELEASE = Path("b/ROMneziaDesignerQnD_artefacts/Release")
NATIVE = (
    Path("Standalone/ROMneziaDesignerQnD.exe"),
    Path("VST3/ROMneziaDesignerQnD.vst3/Contents/x86_64-win/ROMneziaDesignerQnD.vst3"),
    Path("VST3/ROMneziaDesignerQnD.vst3/Contents/Resources/moduleinfo.json"),
)
PROJECTOR = Path("b/QndSc55CacheProjection_artefacts/Release/QndSc55CacheProjection.exe")
TARGETS = ("ROMneziaDesignerQnD_Standalone", "ROMneziaDesignerQnD_VST3", "QndSc55CacheProjection")


def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def record(path, root):
    return {"path": path.relative_to(root).as_posix(), "bytes": path.stat().st_size, "sha256": digest(path)}


def run(command, output, env, log_name, timeout):
    log = output / log_name
    print(log_name, flush=True)
    with log.open("wb") as stream:
        result = subprocess.run([str(arg) for arg in command], cwd=output, env=env, stdout=stream,
                                stderr=subprocess.STDOUT, timeout=timeout)
    if result.returncode:
        print(log.read_text(encoding="utf-8", errors="replace")[-7500:], file=sys.stderr)
        raise SystemExit(result.returncode)


def configure(args, output, env, map_root):
    command = [
        args.cmake, "-S", SOURCE, "-B", output / "b", "-G", "Visual Studio 17 2022", "-A", "x64",
        "-T", "v143,version=14.36.32532", "-DCMAKE_SYSTEM_VERSION=10.0.26100.0",
        f"-DPython3_EXECUTABLE:FILEPATH={sys.executable}",
        f"-DQND_RESEARCH_ROOT:PATH={SOURCE / 'runtime/legacy'}",
        f"-DQND_NATIVE_ROOT:PATH={SOURCE / 'runtime/native'}",
        f"-DQND_JUCE_ROOT:PATH={SOURCE / 'third_party/juce'}",
        f"-DQND_BRAND_ROOT:PATH={SOURCE / 'assets/brand'}",
        f"-DQND_MU10_EXPERIMENTAL_ROOT:PATH={SOURCE / 'runtime/mu10-inputs-v0.3.13/engine/backends/mu10/experimental'}",
        f"-DQND_USER_MANUAL_PDF:FILEPATH={MANUAL}",
        f"-DQND_MSVC_PATH_MAP_ROOT:PATH={map_root}",
        "-DFETCHCONTENT_FULLY_DISCONNECTED=ON", "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=FALSE",
        "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=FALSE",
        "-DQND_BUILD_SETUP_TOOLS=ON", "-DQND_BUILD_STANDALONE=ON", "-DQND_BUILD_TESTS=OFF",
        "-DQND_EMBED_OWNER_MEDIA_DEFAULTS=OFF", "-DQND_ENABLE_HISTORICAL_GLYPH_ARTWORK=OFF",
        "-DQND_ENABLE_MASTER_SEAL_ARTWORK=ON", "-DQND_ENABLE_SUPPLIED_COIN_ARTWORK=ON",
        "-DQND_ENABLE_MOODX_PSX=OFF", "-DQND_ENABLE_MU10_EVIDENCE_BACKEND=OFF",
        "-DQND_ENABLE_MU10_OBOE_BACKEND=ON", "-DQND_MIT_EFFECTS_BUILD_TESTS=OFF",
        "-DQND_VSC_OWNER_VOICE_TABLES=ON", "-DQND_VSC_STATIC_FALLBACKS=ON",
        "-DQND_LOCAL_RPG_NUMERIC_FONT:FILEPATH=", "-DQND_OWNER_ASSETS:PATH=",
        "-DQND_OWNER_MEDIA:PATH=", "-DQND_OWNER_SC55:PATH=", "-DQND_OWNER_VSC_MODULE:FILEPATH=",
    ]
    if args.vs_instance:
        command.append(f"-DCMAKE_GENERATOR_INSTANCE={args.vs_instance.resolve(strict=True)}")
    run(command, output, env, "native-configure.log", 300)


def build(args, output, env, system32):
    project = output / "b/ROMneziaDesignerQnD_VST3.vcxproj"
    original = project.read_bytes()
    if b"attrib +s " in original:
        attrib = str(system32 / "attrib.exe").encode("utf-8")
        # JUCE's Windows bundle command calls attrib without a path.
        project.write_bytes(original.replace(b"attrib +s ", b'"' + attrib + b'" +s '))
    run([args.cmake, "--build", output / "b", "--config", "Release", "--parallel", args.jobs, "--target",
         *TARGETS, "--", "/p:UseMultiToolTask=true", "/p:EnforceProcessCountAcrossBuilds=true",
         "/p:CL_MPCount=4"], output, env, "native-release.log", 1800)

    version = json.loads((SOURCE / "config/version.json").read_bytes())["product_version"]
    info_path = output / RELEASE / NATIVE[2]
    module_info = json.loads(re.sub(r'("(?:\\.|[^"\\])*")|,(?=\s*[}\]])',
                                    lambda match: match[1] or "", info_path.read_text(encoding="utf-8")))
    if module_info["Version"] != version:
        raise ValueError("The VST3 module version does not match the product version.")
    manual = MANUAL.read_bytes()
    for relative in NATIVE[:2]:
        if (output / RELEASE / relative).read_bytes().count(manual) != 1:
            raise ValueError(f"{relative.name} does not contain the expected manual.")
    built = [record(output / RELEASE / relative, output) for relative in NATIVE]
    built.append(record(output / PROJECTOR, output))
    for relative in NATIVE:
        staged = output / "payload" / relative
        staged.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(output / RELEASE / relative, staged)
    result = {
        "status": "PASS",
        "version": version,
        "built": built,
        "classIds": sorted(item["CID"] for item in module_info["Classes"]),
        "manualSha256": digest(MANUAL),
        "configureLogSha256": digest(output / "native-configure.log"),
        "nativeLogSha256": digest(output / "native-release.log"),
    }
    (output / "native-qualification.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(output / "payload", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="Empty build directory on the source drive")
    parser.add_argument("--configure-only", action="store_true")
    parser.add_argument("--cmake", default=shutil.which("cmake") or "cmake")
    parser.add_argument("--vs-instance", type=Path)
    parser.add_argument("--jobs", type=int, default=6)
    args = parser.parse_args()
    if sys.platform != "win32" or sys.version_info < (3, 12):
        parser.error("Use Windows with Python 3.12 or newer.")
    if args.jobs < 1:
        parser.error("--jobs must be positive.")
    if not MANUAL.is_file():
        parser.error("Use the complete source checkout with CMakeLists.txt and docs/manual/.")
    output = args.output.resolve()
    if output == SOURCE:
        parser.error("Use a build output directory separate from the checkout root.")
    try:
        map_root = Path(os.path.commonpath((SOURCE, output)))
    except ValueError:
        parser.error("The output and source directories must be on the same drive.")
    if map_root == Path(map_root.anchor):
        parser.error("Choose an output directory with a common non-root parent with the source.")
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        parser.error("Use an empty output directory.")
    if shutil.disk_usage(output).free < (2_000_000_000 if args.configure_only else 8_000_000_000):
        parser.error("The output drive has insufficient free space.")

    env = {key: value for key, value in os.environ.items()
           if not key.upper().startswith(("QND_", "ROMNEZIA_", "PYTHON", "CMAKE_GENERATOR", "DOTNET_"))}
    system32 = Path(os.environ["SystemRoot"]) / "System32"
    env.update(PYTHONUTF8="1", PYTHONDONTWRITEBYTECODE="1")
    env["PATH"] = os.pathsep.join((str(system32), env["PATH"]))
    configure(args, output, env, map_root)
    if not args.configure_only:
        build(args, output, env, system32)


if __name__ == "__main__":
    main()
