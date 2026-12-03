"""Stage the pinned CPython and NumPy archives beside the Windows setup wizard."""

import argparse
import hashlib
import json
from pathlib import Path
import tempfile
from zipfile import ZipFile


CPYTHON = "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3"
NUMPY = "08beddf13648eb95f8d867350f6a018a4be2e5ad54c8d8caed89ebca558b2818"


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def stage(python, wheel, package):
    if sha256(python) != CPYTHON or sha256(wheel) != NUMPY:
        raise ValueError("Setup runtime archives did not match the pinned checksums")
    if not (package / "ROMnezia-QnD-Setup.exe").is_file():
        raise ValueError("Choose the published setup wizard folder")
    destination = package / "runtime"
    if destination.exists():
        raise ValueError("The wizard already has a runtime")
    with tempfile.TemporaryDirectory(prefix=".staging-runtime-", dir=package) as temporary:
        runtime = Path(temporary) / "runtime"
        with ZipFile(python) as archive:
            archive.extractall(runtime)
        with ZipFile(wheel) as archive:
            archive.extractall(runtime / "Lib/site-packages")
        (runtime / "python312._pth").write_text(
            "python312.zip\n.\nLib\\site-packages\n..\\support\\scripts\n", encoding="ascii"
        )
        receipt = {
            "interpreter": {"version": "3.12.10", "sha256": CPYTHON},
            "numpy": {"version": "1.26.4", "sha256": NUMPY},
            "files": {path.relative_to(runtime).as_posix(): sha256(path)
                      for path in sorted(runtime.rglob("*")) if path.is_file()},
        }
        (runtime / "runtime-lock.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
        runtime.rename(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("python_archive", type=Path)
    parser.add_argument("numpy_wheel", type=Path)
    parser.add_argument("wizard_package", type=Path)
    args = parser.parse_args()
    try:
        stage(args.python_archive, args.numpy_wheel, args.wizard_package)
    except (ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
