"""Fit the full Virtual Bank with its native Q15 guard and terminal geometry."""

from dataclasses import dataclass
import math

import numpy as np

import Gm98NoiseFit as core
from AudioWarholPreparation import fitter


RATE = 22_050
TERMINAL_SUFFIX = 17


@dataclass(frozen=True)
class Geometry:
    asset_id: str
    frames: int
    loop_length: int
    mode: int

    def __post_init__(self):
        if (not 2 <= self.frames <= 65_535 or not 0 < self.loop_length < self.frames
                or self.mode not in (0, 2) or (self.mode == 2 and self.loop_length != TERMINAL_SUFFIX)):
            raise ValueError(f"Unsupported Virtual Bank point geometry: {self.asset_id}")

    @classmethod
    def from_waveform(cls, asset_id, identity):
        if identity["sampleRate"] != RATE:
            raise ValueError(f"Unexpected Virtual Bank point clock: {asset_id}")
        return cls(asset_id, identity["frames"], identity["loopLength"], identity["loopMode"])

    @property
    def guard(self):
        return self.frames - 1

    @property
    def boundary(self):
        return self.guard - self.loop_length


class NativeConversion(core.Conversion):
    """The 4x FIR, using the native wrap after the guard or a zero tail."""

    def __init__(self, frames, wrap=None):
        self.size = (frames - 1) * core.FACTOR + 1
        self.right = None
        if wrap is not None:
            loop_length = frames - 1 - wrap
            self.right = wrap * core.FACTOR + np.arange(1, core.RADIUS + 1) % (loop_length * core.FACTOR)

    def down(self, generated):
        before = np.full(core.RADIUS, generated[0])
        after = np.zeros(core.RADIUS) if self.right is None else generated[self.right]
        padded = np.concatenate((before, generated, after))
        return np.convolve(padded, core.FIR, mode="valid")[::core.FACTOR]

    def transpose(self, frames):
        impulse = np.zeros(self.size)
        impulse[::core.FACTOR] = frames
        padded = np.convolve(impulse, core.FIR, mode="full")
        folded = padded[core.RADIUS:core.RADIUS + self.size].copy()
        folded[0] += padded[:core.RADIUS].sum()
        if self.right is not None:
            np.add.at(folded, self.right, padded[-core.RADIUS:])
        return folded


def rms(points):
    return math.sqrt(core.norm_squared(points.astype(np.float64, copy=False)) / len(points))


def matched_loop(points, energy, start, guard, delta):
    """Match RMS over the free component of the exact guard constraint."""
    free = points.astype(np.float64, copy=True)
    midpoint = (free[start] + free[guard]) * .5
    free[start] = free[guard] = midpoint
    available = max(0., energy - delta * delta * .5)
    measured = core.norm_squared(free)
    if measured:
        free *= math.sqrt(available / measured)

    midpoint = free[start]
    if delta == 0.:
        free[start] = free[guard] = midpoint
    else:
        # The signed-byte guard delta is dyadic. Use a common binary32
        # grid so the final pair still subtracts to that exact delta.
        lower, upper = midpoint - delta * .5, midpoint + delta * .5
        step = float(np.spacing(np.float32(max(1., abs(lower), abs(upper)))))
        free[start] = round(lower / step) * step
        free[guard] = free[start] + delta
    output = free.astype("<f4")
    if float(output[guard]) - float(output[start]) != delta:
        raise RuntimeError("Virtual Bank guard delta changed after binary32 rounding")
    return output


def match_level(points, energy, final_zero=False):
    output = points.astype(np.float64, copy=True)
    if final_zero:
        output[-1] = 0.
    measured = core.norm_squared(output)
    if measured:
        output *= math.sqrt(energy / measured)
    return output.astype("<f4")


def fit_wave(geometry, source, modes=("residual",), *, fit=.999, seed_words, check_phase=True,
             audio_warhol=None):
    """Produce the selected variants from one fitted oversampled buffer."""
    modes = tuple(modes)
    if (not modes or len(modes) != len(set(modes))
            or not set(modes) <= {"approximation", "residual"} or not 0 < fit < 1):
        raise ValueError("Invalid Virtual Bank output modes or fit")
    source = np.asarray(source, dtype=np.float64)
    if source.shape != (geometry.frames,) or not np.isfinite(source).all():
        raise ValueError(f"Invalid Virtual Bank reference: {geometry.asset_id}")

    terminal = geometry.mode == 2
    reference = source
    delta = 0.
    edges = ()
    phase_loop = None
    start, guard = geometry.boundary, geometry.guard
    pin_terminal_zero = False
    if terminal:
        if np.any(source[start + 1:] != 0.):
            raise ValueError(f"Virtual Bank terminal suffix changed: {geometry.asset_id}")
        reference = source[:start + 1]
        pin_terminal_zero = reference[-1] == 0.
        if pin_terminal_zero:
            edges = ((-1, start),)
        conversion = NativeConversion(reference.size)
    else:
        delta = float(reference[guard] - reference[start])
        if delta * 128 != round(delta * 128):
            raise ValueError(f"Unexpected Virtual Bank signed-byte guard delta: {geometry.asset_id}")
        edges = ((start, guard),)
        if geometry.loop_length > 1:
            phase_loop = (start, guard)
        conversion = NativeConversion(reference.size, start)

    energy = core.norm_squared(reference)
    loss = 1 - fit
    available = energy - delta * delta * .5
    # Leave enough error budget for normalizing the free component onto
    # the reference energy sphere, then measure the actual binary32 export.
    if available > 0:
        loss *= max(0., 1 - loss * energy / (4 * available))
    working_fit = min(np.nextafter(1., 0.), 1 - loss)
    rng = np.random.Generator(np.random.PCG64(np.random.SeedSequence(seed_words)))
    primary = "residual" if "residual" in modes else "approximation"
    solve = fitter(core.fit_wave, audio_warhol, split_frames=() if terminal else (start,))
    fitted = solve(reference, RATE, phase_loop, working_fit, rng, primary, check_phase,
                   seam_edges=edges, conversion=conversion)
    generated = fitted.generated
    if terminal:
        generated = np.pad(generated, (0, geometry.frames * core.FACTOR - generated.size))

    exports = {}
    for mode in modes:
        approximate = mode == "approximation"
        points = conversion.down(fitted.generated) if approximate else fitted.output
        if terminal:
            prefix = match_level(points, energy, pin_terminal_zero)
            output = np.pad(prefix, (0, geometry.frames - reference.size))
        else:
            output = matched_loop(points, energy, start, guard, delta if approximate else 0.)
        score = 1 - core.norm_squared(source - output) / energy if energy else 1.
        target_rms, export_rms = rms(source), rms(output)
        if (not np.isfinite(output).all() or (energy and abs(export_rms - target_rms) > 1e-7)
                or (audio_warhol is None and approximate and score < fit)):
            raise RuntimeError(f"Virtual Bank generated fit, RMS or finite check failed: {geometry.asset_id}")
        provenance = {
            "fit": fitted.metrics["fit"], "workingFitTarget": working_fit,
            "phaseBefore": fitted.metrics.get("phaseBefore"), "phaseAfter": fitted.metrics.get("phaseAfter"),
            "reflected": fitted.metrics.get("reflected", False),
            "exportReferenceFit": score, "referenceRms": target_rms, "exportRms": export_rms,
            "clipSamples": int(np.count_nonzero(np.abs(output) > 1.)),
            "peak": float(np.abs(output).max()),
            "nativeBoundary": start, "terminalSuffix": TERMINAL_SUFFIX if terminal else 0,
            "nativeGuardDelta": float(source[guard] - source[start]),
            "exportGuardDelta": float(output[guard]) - float(output[start]),
            "residualConversionRelativeError": (fitted.metrics.get("residualConversionRelativeError")
                                                if not approximate else None),
        }
        if audio_warhol is not None:
            provenance.update(retainedFit=fitted.metrics["retainedFit"], audioWarhol=fitted.metrics["audioWarhol"])
        exports[mode] = core.FittedWave(output, generated, provenance)
    return exports
