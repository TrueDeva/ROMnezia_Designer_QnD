"""Fit Canvas PCM in memory using the native DPCM loop geometry."""

from dataclasses import dataclass
import hashlib
import json
import math
import struct

import numpy as np

import Gm98NoiseFit as core
from AudioWarholPreparation import fitter


METADATA_SHA256 = "548dd6b469e8fcc27903b1effcbbdd46cfd0009d490b5e882f963d2c83f19cfe"
DEFAULT_FIT = .999
POINT_RATE = 32_000
SOURCE_MAGIC = b"QNDCANV1"
FAMILY_DIVISORS = {"series88": 131072, "studio": 134217728}
MODES = ("one-shot", "forward", "ping-pong")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


@dataclass(frozen=True)
class Geometry:
    asset_id: str
    frames: int
    mode: str
    loop_start: int | None
    predictor_divisor: int

    def __post_init__(self):
        if self.frames < 2 or self.mode not in MODES:
            raise ValueError(f"Invalid Canvas extent or mode: {self.asset_id}")
        if self.mode == "one-shot":
            if self.loop_start is not None:
                raise ValueError(f"One-shot has a loop: {self.asset_id}")
        elif self.loop_start is None or not 0 <= self.loop_start < self.frames - 1:
            raise ValueError(f"Invalid Canvas loop extent: {self.asset_id}")

    @property
    def last(self):
        return self.frames - 1

    @property
    def predecessor(self):
        if self.loop_start is None:
            return None
        # QnD uses the final point itself for an inclusive zero-drift loop from zero.
        return self.loop_start - 1 if self.loop_start else self.last


def read_metadata(encoded):
    if sha256(encoded) != METADATA_SHA256:
        raise ValueError("Canvas metadata SHA-256 mismatch")
    source = json.loads(encoded)
    geometries = []
    if source["schema"] != 1 or len(source["patches"]) != 6:
        raise ValueError("Unexpected Canvas patch metadata")
    for asset in source["canvasWaves"]:
        name = asset["id"]
        loop = asset["loop"]
        if asset["initialPoint"] != 0:
            raise ValueError(f"Unexpected Canvas initial point: {name}")
        if loop is not None and (loop["lastPointInclusive"] != asset["frames"] - 1
                                 or loop["sourceDeltaSum"] != 0):
            raise ValueError(f"Unexpected Canvas loop end or drift: {name}")
        divisor = FAMILY_DIVISORS[name.split("-", 1)[0]]
        if asset["predictorDivisor"] != divisor:
            raise ValueError(f"Unexpected Canvas predictor scale: {name}")
        geometries.append(Geometry(name, asset["frames"], asset["playbackMode"],
                                   loop["firstPoint"] if loop else None, divisor))
    if len(geometries) != 72 or sum(g.frames for g in geometries) != 1_551_156:
        raise ValueError("Unexpected Canvas projection roster")
    return geometries


def source_wire_bytes(geometries):
    return 12 + sum(12 + len(g.asset_id) + 4 * g.frames for g in geometries)


def read_source_wire(wire, geometries):
    if len(wire) != source_wire_bytes(geometries) or wire[:8] != SOURCE_MAGIC:
        raise ValueError("Wrong Canvas source stream extent or magic")
    if struct.unpack_from("<I", wire, 8)[0] != len(geometries):
        raise ValueError("Wrong Canvas source asset count")
    offset = 12
    samples = []
    for geometry in geometries:
        name = geometry.asset_id.encode("ascii")
        name_size = struct.unpack_from("<I", wire, offset)[0]
        offset += 4
        if name_size != len(name) or wire[offset:offset + name_size] != name:
            raise ValueError(f"Canvas source order differs at {geometry.asset_id}")
        offset += name_size
        frames, divisor = struct.unpack_from("<II", wire, offset)
        offset += 8
        if frames != geometry.frames or divisor != geometry.predictor_divisor:
            raise ValueError(f"Canvas source geometry differs at {geometry.asset_id}")
        wave = np.frombuffer(wire, dtype="<f4", offset=offset, count=frames)
        if not np.isfinite(wave).all():
            raise ValueError(f"Canvas source contains non-finite points: {geometry.asset_id}")
        samples.append(wave)
        offset += 4 * frames
    return samples


def point_terms(geometry, index):
    """Linear coefficients for the inclusive, zero-drift native point law."""
    last = geometry.last
    if index <= last:
        return ((max(0, index), 1.),)
    start = geometry.loop_start
    if start is None:
        return ((last, 1.),)
    length = geometry.frames - start
    offset = (index - geometry.frames) % (length * (2 if geometry.mode == "ping-pong" else 1))
    if geometry.mode == "ping-pong":
        if offset < length:
            before_reverse = last - offset - 1
            return ((last, 2.), (before_reverse if before_reverse >= 0 else last, -1.))
        offset -= length
    return ((last, 1.), (start + offset, 1.), (geometry.predecessor, -1.))


def virtual_point(geometry, points, index):
    return sum(float(points[i]) * weight for i, weight in point_terms(geometry, index))


class CanvasConversion(core.Conversion):
    """The shared 4x FIR with Canvas continuation and an exact transpose."""

    def __init__(self, geometry):
        # Keep the full inclusive native point range. Virtual time starts one
        # oversampled tick beyond the final native point.
        self.size = geometry.last * core.FACTOR + 1
        self.right_indices = np.zeros((core.RADIUS, 6), dtype=np.intp)
        self.right_weights = np.zeros((core.RADIUS, 6), dtype=np.float64)
        for row, tick in enumerate(range(self.size, self.size + core.RADIUS)):
            index, subframe = divmod(tick, core.FACTOR)
            fraction = subframe / core.FACTOR
            terms = [(i * core.FACTOR, w * (1 - fraction)) for i, w in point_terms(geometry, index)]
            terms.extend((i * core.FACTOR, w * fraction) for i, w in point_terms(geometry, index + 1))
            columns, weights = zip(*terms)
            self.right_indices[row, :len(terms)] = columns
            self.right_weights[row, :len(terms)] = weights

    def right_halo(self, generated):
        return np.sum(generated[self.right_indices] * self.right_weights, axis=1)

    def down(self, generated):
        head = np.full(core.RADIUS, generated[0], dtype=np.float64)
        padded = np.concatenate((head, generated, self.right_halo(generated)))
        return np.convolve(padded, core.FIR, mode="valid")[::core.FACTOR]

    def transpose(self, frames):
        impulse = np.zeros(self.size, dtype=np.float64)
        impulse[::core.FACTOR] = frames
        padded = np.convolve(impulse, core.FIR, mode="full")
        folded = padded[core.RADIUS:core.RADIUS + self.size].copy()
        folded[0] += padded[:core.RADIUS].sum()
        np.add.at(folded, self.right_indices, padded[-core.RADIUS:, None] * self.right_weights)
        return folded


def rms(values):
    return math.sqrt(core.norm_squared(values.astype(np.float64, copy=False)) / len(values))


def fit_wave(geometry, source, mode, *, fit=DEFAULT_FIT, seed=917, asset_index=0, check_phase=True,
             audio_warhol=None):
    if mode not in ("approximation", "residual") or not 0 < fit < 1:
        raise ValueError("Unknown Canvas mode or fit outside 0 to 1")
    reference = np.asarray(source, dtype=np.float64)
    if reference.shape != (geometry.frames,) or not np.isfinite(reference).all():
        raise ValueError(f"Invalid Canvas reference: {geometry.asset_id}")
    start = geometry.loop_start
    predecessor = geometry.predecessor
    constrained = predecessor is not None and predecessor != geometry.last
    if constrained and reference[-1] != reference[predecessor]:
        raise ValueError(f"Nonzero native Canvas loop drift: {geometry.asset_id}")
    edges = ((predecessor, geometry.last),) if constrained else ()
    loop = None if start is None else (start, geometry.frames)
    conversion = CanvasConversion(geometry)
    rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence([seed, asset_index])))
    # Compensate for the worst-case rotation error when level matching a close
    # fit to the reference norm. The requested fit also applies to the export.
    loss = 1 - fit
    working_fit = min(np.nextafter(1., 0.), 1 - loss * (1 - loss / 4))
    solve = fitter(core.fit_wave, audio_warhol)
    result = solve(reference, POINT_RATE, loop, working_fit, rng, mode, check_phase,
                   seam_edges=edges, conversion=conversion)
    output = result.output
    repair = None
    if constrained:
        repair = float(output[-1]) - float(output[predecessor])
        # Eliminate the last binary32 rounding difference, including near zero.
        # Assign one rounded value to both points, then use one RMS multiplier.
        if repair:
            closed = output.astype(np.float64)
            closed[-1] = closed[predecessor] = (closed[-1] + closed[predecessor]) / 2
            closed_rms = rms(closed)
            if closed_rms:
                closed *= rms(reference) / closed_rms
            output = closed.astype("<f4")
        if output[-1] != output[predecessor]:
            raise RuntimeError(f"Inexact Canvas loop closure: {geometry.asset_id}")
    reference_energy = core.norm_squared(reference)
    export_fit = 1 - core.norm_squared(reference - output) / reference_energy if reference_energy else 1.
    if audio_warhol is None and mode == "approximation" and export_fit < fit:
        raise RuntimeError(f"Exported {geometry.asset_id} meets {export_fit:.17g}, below {fit}")
    metrics = dict(result.metrics)
    for key in ("referenceGuardJump", "exportGuardJump", "exportSeamSlopeDifference"):
        metrics.pop(key, None)
    metrics.update({
        "workingFitTarget": working_fit,
        "exportReferenceFit": export_fit,
        "referenceRms": rms(reference),
        "exportRms": rms(output),
        "clipSamples": int(np.count_nonzero(np.abs(output) > 1)),
        "peak": float(np.abs(output).max()),
        "loopClosureBeforeRepair": repair,
        "loopClosureAfterRepair": float(output[-1] - output[predecessor]) if constrained else None,
        "nativeTailFirst": virtual_point(geometry, output, geometry.frames),
        "nativeEndpoint": float(output[-1]),
        "generatedFloat32Sha256": sha256(output.tobytes()),
    })
    return core.FittedWave(output, result.generated, metrics)
