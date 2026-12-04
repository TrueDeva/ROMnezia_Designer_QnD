"""Fit full-bank Canvas waves in native playback order with exact boundaries."""

from dataclasses import dataclass
import math

import numpy as np

import CanvasNoiseFit as legacy
import Gm98NoiseFit as core
from AudioWarholPreparation import fitter


@dataclass(frozen=True)
class Geometry:
    asset_id: str
    frames: int
    mode: str
    loop_start: int | None

    def __post_init__(self):
        if self.frames < 2:
            raise ValueError(f"Invalid Canvas point count: {self.asset_id}")
        if self.mode in ("one-shot", "reverse-one-shot"):
            valid = self.loop_start is None
        else:
            valid = (self.mode in ("forward", "ping-pong")
                     and self.loop_start is not None and 0 <= self.loop_start < self.frames)
        if not valid:
            raise ValueError(f"Invalid Canvas playback geometry: {self.asset_id}")

    @classmethod
    def from_waveform(cls, asset_id, identity):
        if (identity["sampleRate"] != legacy.POINT_RATE or identity["initialPoint"]
                or identity["endOverride"] or identity["loopDeltaSum"] or identity["absolutePcm"]):
            raise ValueError(f"Unsupported Canvas continuation: {asset_id}")
        result = cls(asset_id, identity["frameCount"], identity["playbackMode"], identity["loopStart"])
        end = result.last if result.loop_start is not None else None
        if identity["loopEndInclusive"] != end:
            raise ValueError(f"Invalid native Canvas loop end: {asset_id}")
        return result

    @property
    def last(self):
        return self.frames - 1

    @property
    def predecessor(self):
        if self.loop_start is None:
            return None
        return self.loop_start - 1 if self.loop_start else self.last


def match_rms(points, target_rms):
    unmatched = legacy.rms(points)
    gain = target_rms / unmatched if unmatched else 1.
    return (points * gain).astype("<f4"), unmatched, gain


def restore_pins(output, reference_energy, indices, values):
    """Match the energy of the free points while keeping fixed points exact."""
    if np.array_equal(output[indices].view("<u4"), values.astype("<f4").view("<u4")):
        return output
    free = np.ones(output.size, dtype=bool)
    free[indices] = False
    finished = output.astype(np.float64)
    free_energy = core.norm_squared(finished[free])
    remaining = max(0., reference_energy - core.norm_squared(values))
    if free_energy:
        finished[free] *= math.sqrt(remaining / free_energy)
    finished[indices] = values
    return finished.astype("<f4")


def fit_wave(geometry, source, modes=("residual",), *, fit=legacy.DEFAULT_FIT,
             seed_words, check_phase=True, audio_warhol=None):
    """Solve once in oversampled time, then return the requested native exports."""
    modes = tuple(modes)
    if (not modes or len(modes) != len(set(modes))
            or not set(modes) <= {"approximation", "residual"} or not 0 < fit < 1):
        raise ValueError("Invalid Canvas output modes or fit")
    reference = np.asarray(source, dtype=np.float64)
    if reference.shape != (geometry.frames,) or not np.isfinite(reference).all():
        raise ValueError(f"Invalid Canvas reference: {geometry.asset_id}")
    reverse = geometry.mode == "reverse-one-shot"
    audible = reference[::-1] if reverse else reference
    start = geometry.loop_start
    predecessor = geometry.predecessor
    singleton = start == geometry.last
    edges = []
    if predecessor is not None and predecessor != geometry.last:
        if reference[-1] != reference[predecessor]:
            raise ValueError(f"Nonzero native Canvas loop drift: {geometry.asset_id}")
        edges.append((predecessor, geometry.last))

    pins = [0, geometry.last] if reverse else []
    pins = [index for index in pins if audible[index] == 0]
    if singleton:
        # The held point and its predecessor must share both level and slope.
        # A constant tail has no periodic bins; score the audible waveform.
        pins = [geometry.last]
    edges.extend((-1, index) for index in pins)
    loop = None if start is None or singleton else (start, geometry.frames)
    conversion = legacy.CanvasConversion(geometry)
    rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence(seed_words)))
    loss = 1 - fit
    working_fit = min(np.nextafter(1., 0.), 1 - loss * (1 - loss / 4))
    primary = "residual" if "residual" in modes else "approximation"
    solve = fitter(core.fit_wave, audio_warhol, split_frames=(start,) if singleton else ())
    solved = solve(audible, legacy.POINT_RATE, loop, working_fit, rng, primary, check_phase,
                   seam_edges=edges, conversion=conversion)
    generated = np.ascontiguousarray(solved.generated[::-1] if reverse else solved.generated)
    energy = core.norm_squared(audible)
    reference_rms = legacy.rms(audible)
    exports = {}
    for mode in modes:
        metrics = dict(solved.metrics)
        output = solved.output
        if mode != primary:
            output, unmatched, gain = match_rms(conversion.down(solved.generated), reference_rms)
            metrics.update(unmatchedRms=unmatched, rmsGain=gain, exactNull=unmatched == 0,
                           nearNull=0 < unmatched < reference_rms * 1e-6,
                           residualConversionRelativeError=None)

        repair = None
        if edges and predecessor is not None:
            repair = float(output[-1]) - float(output[predecessor])
        if singleton:
            value = audible[-1] if mode == "approximation" else 0.
            output = restore_pins(output, energy, [predecessor, geometry.last],
                                  np.array([value, value]))
        elif pins:
            values = audible[pins] if mode == "approximation" else np.zeros(len(pins))
            output = restore_pins(output, energy, pins, values)
        elif repair:
            closed = output.astype(np.float64)
            closed[-1] = closed[predecessor] = (closed[-1] + closed[predecessor]) / 2
            output, _, _ = match_rms(closed, reference_rms)

        if not np.isfinite(output).all():
            raise RuntimeError(f"Non-finite Canvas output: {geometry.asset_id}")
        if predecessor is not None and output[-1] != output[predecessor]:
            raise RuntimeError(f"Inexact Canvas loop closure: {geometry.asset_id}")
        measured_fit = 1 - core.norm_squared(audible - output) / energy if energy else 1.
        if audio_warhol is None and mode == "approximation" and measured_fit < fit:
            raise RuntimeError(f"Exported {geometry.asset_id} meets {measured_fit:.17g}, below {fit}")
        output_energy = core.norm_squared(output.astype(np.float64))
        for key in ("referenceGuardJump", "exportGuardJump", "exportSeamSlopeDifference"):
            metrics.pop(key, None)
        metrics.update({
            "measurementOrder": "reverse" if reverse else "forward",
            "workingFitTarget": working_fit,
            "exportReferenceFit": measured_fit,
            "exportReferenceCorrelation": (float(np.dot(output, audible)) / math.sqrt(output_energy * energy)
                                           if output_energy and energy else None),
            "referenceRms": reference_rms,
            "exportRms": legacy.rms(output),
            "clipSamples": int(np.count_nonzero(np.abs(output) > 1)),
            "peak": float(np.abs(output).max()),
            "loopClosureBeforeRepair": repair,
            "loopClosureAfterRepair": float(output[-1] - output[predecessor]) if predecessor is not None else None,
            "audibleStartPoint": float(output[0]),
        })
        stored = np.ascontiguousarray(output[::-1] if reverse else output)
        metrics.update(nativeEndpoint=float(stored[-1]),
                       nativeTailFirst=legacy.virtual_point(geometry, stored, geometry.frames),
                       generatedFloat32Sha256=legacy.sha256(stored.tobytes()))
        exports[mode] = core.FittedWave(stored, generated, metrics)
    return exports
