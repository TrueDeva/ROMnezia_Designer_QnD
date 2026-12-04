"""Project the active Virtual Bank voice tables from an exact owner driver."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import sys


ROSTER = Path(__file__).resolve().parents[1] / "config/owner-media-inputs-v1.json"
MAGIC = b"QNDVSCD1"
SIDECAR_BYTES = 4252
SIDECAR_SHA256 = "686e15b0c07249fa86e086c1306a120e8e50a1f04ed8da2f2d9995034a620227"
SYSTEM_MAGIC = b"QNDVSCS1"
SYSTEM_BYTES = 612
SYSTEM_SHA256 = "882961ba488bcd34ce05f75eb5e7f6f502ee6548e2596f9b4d377c0231a4844e"

# These file offsets are specific to the roster's exact VSC.vxd. Each span
# was independently matched to the compiled native table and the mapped
# LE object. The sidecar carries only these nine arrays.
VOICE_TABLES = (
    ("lfoPeriod", 0xB763C, 128 * 2),
    ("lfoPhaseDenominator", 0xB773C, 128 * 2),
    ("lfoPitchOffset", 0xB753C, 128 * 2),
    ("lfoSine", 0xBA77C, 100 * 4),
    ("tvaDurationIndex", 0xB7014, 128 * 2),
    ("tvaDurationCurve", 0xB7114, 256 * 4),
    ("tvfBase", 0xB9B78, 129 * 4),
    ("tvfScale", 0xB9D7C, 128 * 4),
    ("tvfKeyFollowRows", 0xB9F7C, 3 * 128 * 2),
)


def read_owner_driver(driver: Path) -> bytes:
    roster = json.loads(ROSTER.read_bytes())
    pins = [entry for entry in roster["files"] if entry["placement"] == "VSC.vxd"]
    if roster["schema"] != 1 or len(pins) != 1:
        raise ValueError("The exact Virtual Bank driver identity is missing")
    pin, = pins
    with driver.open("rb") as stream:
        source = stream.read(pin["bytes"] + 1)
    if len(source) != pin["bytes"] or sha256(source).hexdigest() != pin["sha256"]:
        raise ValueError("Virtual Bank driver source identity differs")
    return source


def project_driver_tables(driver: Path) -> bytes:
    source = read_owner_driver(driver)
    tables = (source[offset:offset + size] for _, offset, size in VOICE_TABLES)
    result = MAGIC + b"".join(tables)
    if len(result) != SIDECAR_BYTES or sha256(result).hexdigest() != SIDECAR_SHA256:
        raise ValueError("Virtual Bank driver tables differ from the verified projection")
    return result


def project_system_tables(driver: Path) -> bytes:
    source = read_owner_driver(driver)
    # The reserve vector uses physical part order 10, 1..9, 11..16.
    physical = source[0xB9774:0xB9784]
    reserves = physical[1:10] + physical[:1] + physical[10:]
    denials = source[0xB5920:0xB5920 + 60]
    # Each native reverb record supplies two coefficients and twenty tap
    # positions. The runtime does not need the fields between those spans.
    records = (0xBB070 + 0x98 * index for index in range(6))
    reverb = b"".join(source[row:row + 8] + source[row + 0x18:row + 0x68] for row in records)
    result = SYSTEM_MAGIC + reserves + denials + reverb
    if len(result) != SYSTEM_BYTES or sha256(result).hexdigest() != SYSTEM_SHA256:
        raise ValueError("Virtual Bank system tables differ from the verified projection")
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path, help="Exact owner-supplied VSC.vxd")
    parser.add_argument("--system", action="store_true", help="Project voice reserves, GS denials and native reverb")
    args = parser.parse_args()
    if sys.stdout.isatty():
        parser.error("Read the driver table projection through a pipe")
    try:
        project = project_system_tables if args.system else project_driver_tables
        sys.stdout.buffer.write(project(args.driver))
        sys.stdout.buffer.flush()
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
