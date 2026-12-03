"""Fit only a 4x generated noise buffer against a native-rate target."""

from dataclasses import dataclass
import math

import numpy as np


FACTOR = 4
RADIUS = 32
FIXED_SCALE = 2**40
MAX_FIT_STEPS = 96
MAX_LIFT_STEPS = 128
positions = np.arange(-RADIUS, RADIUS + 1, dtype=np.float64)
FIR = np.sinc(positions / FACTOR) * np.blackman(2 * RADIUS + 1)
FIR /= FIR.sum()


def norm_squared(values):
    return float(np.sum(values * values))


def quantize(values):
    return np.rint(values * FIXED_SCALE) / FIXED_SCALE


class Conversion:
    """FIR decimation and its exact transpose, including the halo folding."""

    def __init__(self, frames, loop):
        self.size = frames * FACTOR
        self.left = np.zeros(RADIUS, dtype=np.intp)
        positions = np.arange(self.size, self.size + RADIUS)
        if loop is None:
            self.right = np.full(RADIUS, self.size - 1, dtype=np.intp)
        else:
            start, end = loop
            self.right = FACTOR * start + (positions - FACTOR * end) % (FACTOR * (end - start))

    def down(self, generated):
        padded = np.concatenate((generated[self.left], generated, generated[self.right]))
        return np.convolve(padded, FIR, mode="valid")[::FACTOR]

    def transpose(self, frames):
        impulse = np.zeros(self.size, dtype=np.float64)
        impulse[::FACTOR] = frames
        padded = np.convolve(impulse, FIR, mode="full")
        folded = padded[RADIUS:RADIUS + self.size].copy()
        np.add.at(folded, self.left, padded[:RADIUS])
        np.add.at(folded, self.right, padded[-RADIUS:])
        return folded

    def lift(self, target):
        """Find a transient same-rate comparator using conjugate gradients."""
        tolerance = norm_squared(target) * 1e-24
        coeffs = np.zeros_like(target)
        residual = target.copy()
        direction = residual.copy()
        loss = norm_squared(residual)
        for _ in range(MAX_LIFT_STEPS):
            if loss <= tolerance:
                lifted = self.transpose(coeffs)
                if norm_squared(self.down(lifted) - target) <= max(16 * tolerance, 1e-30):
                    return lifted
                break
            update = self.down(self.transpose(direction))
            weight = loss / float(np.sum(direction * update))
            coeffs += weight * direction
            residual -= weight * update
            remaining = norm_squared(residual)
            direction = residual + (remaining / loss) * direction
            loss = remaining
        raise RuntimeError("The same-rate comparator did not meet its conversion tolerance")


def phase_score(reference, approximation, loop):
    if loop is not None:
        windows = [(slice(*loop), 1.)]
    elif len(reference) >= 64:
        width = 2 ** int(math.log2(min(len(reference), 256)))
        starts = range(0, len(reference) - width + 1, width // 2)
        window = np.hanning(width)
        windows = [(slice(start, start + width), window) for start in starts]
    else:
        return None

    total = 0.
    weight = 0.
    for block, window in windows:
        a = np.fft.rfft(reference[block] * window)[1:]
        b = np.fft.rfft(approximation[block] * window)[1:]
        magnitude = np.abs(a)
        stable = (magnitude > .12 * magnitude.max()) & (np.abs(b) > 0)
        if np.any(stable):
            weights = magnitude[stable]
            total += float(np.sum(weights * (1 - np.cos(np.angle(b[stable]) - np.angle(a[stable])))))
            weight += float(weights.sum())
    return total / weight if weight else None


@dataclass
class FittedWave:
    output: np.ndarray
    generated: np.ndarray
    metrics: dict


def fit_wave(reference, sample_rate, loop, fit, rng, mode, check_phase, *,
             seam_edges=None, conversion=None):
    energy = norm_squared(reference)
    if energy == 0:
        working_points = reference.size * FACTOR if conversion is None else conversion.size
        return FittedWave(np.zeros(reference.size, dtype="<f4"),
                          np.zeros(working_points),
                          {"fit": 1., "steps": 0, "exactNull": True, "clipSamples": 0})

    standard_conversion = conversion is None
    if standard_conversion:
        conversion = Conversion(len(reference), loop)
    if loop is not None and loop[1] == len(reference) and seam_edges is None:
        seam_edges = ((loop[1] - 1, loop[0]),)
    reference_rms = math.sqrt(energy / len(reference))
    generated = quantize(rng.normal(0, reference_rms, conversion.size))
    guard = None
    guards = None
    if seam_edges:
        # Each row preserves one adjacent-frame difference. -1 denotes the
        # fixed zero at the bottom turn of a loop that starts at frame zero.
        edges = sorted({tuple(sorted(edge)) for edge in seam_edges if edge[0] != edge[1]})
        rows = np.zeros((len(edges), len(reference)), dtype=np.float64)
        for row, (first, second) in zip(rows, edges, strict=True):
            if first != -1:
                row[first] = -1.
            row[second] = 1.
        guards = np.array([conversion.transpose(row) for row in rows])
        gram = guards @ guards.T
        dual = np.linalg.solve(gram, guards)
        generated = quantize(generated + (rows @ reference - guards @ generated) @ dual)
    elif loop is not None and (standard_conversion or seam_edges is None):
        start, end = loop
        constraint = np.zeros_like(reference)
        constraint[end], constraint[start] = 1., -1.
        guard = conversion.transpose(constraint)
        guard_norm = norm_squared(guard)
        delta = float(np.sum(constraint * reference)) - float(np.sum(guard * generated))
        generated = quantize(generated + (delta / guard_norm) * guard)

    requested_loss = energy * (1 - fit)
    requested_norm = math.sqrt(requested_loss)
    # Budget the float32 rounding of the decoded approximation at the fit boundary.
    roundoff = 2**-24 * (math.sqrt(energy) + requested_norm)
    target = min(requested_loss * .99999, max(0., requested_norm - roundoff)**2)
    approximation = conversion.down(generated)
    steps = 0
    while steps < MAX_FIT_STEPS:
        error = reference - approximation
        loss = norm_squared(error)
        if loss <= target:
            break
        direction = conversion.transpose(error)
        if guards is not None:
            direction -= (guards @ direction) @ dual
        elif guard is not None:
            direction -= (float(np.sum(direction * guard)) / guard_norm) * guard
        response = conversion.down(direction)
        dot = float(np.sum(error * response))
        response_energy = norm_squared(response)
        if dot <= 0 or response_energy == 0:
            break
        discriminant = dot * dot - response_energy * (loss - target)
        step = ((loss - target) / (dot + math.sqrt(discriminant))
                if discriminant > 0 else dot / response_energy)
        generated = quantize(generated + step * direction)
        approximation = conversion.down(generated)
        steps += 1
    measured_fit = 1 - norm_squared(reference - approximation.astype("<f4")) / energy
    if measured_fit < fit:
        raise RuntimeError(f"Decoded approximation reached {measured_fit:.17g} after {steps} steps, below {fit}")

    phase_before = phase_score(reference, approximation, loop) if check_phase else None
    phase_after = phase_before
    attack_frames = min(len(reference), max(1, round(.01 * sample_rate)))
    attack_loss = norm_squared(reference[:attack_frames] - approximation[:attack_frames])
    comparator = conversion.lift(reference)
    reflected = False
    if phase_before is not None:
        trial = quantize(2 * comparator - generated)
        decoded = conversion.down(trial)
        phase_trial = phase_score(reference, decoded, loop)
        trial_loss = norm_squared(reference - decoded.astype("<f4"))
        trial_attack = norm_squared(reference[:attack_frames] - decoded[:attack_frames])
        if (phase_trial is not None and phase_trial < phase_before
                and trial_loss <= (1 - fit) * energy and trial_attack <= attack_loss + energy * 1e-12):
            generated, approximation = trial, decoded
            measured_fit = 1 - trial_loss / energy
            phase_after = phase_trial
            attack_loss = trial_attack
            reflected = True

    conversion_error = None
    if mode == "residual":
        native_error = reference - approximation
        selected = conversion.down(comparator - generated)
        conversion_error = math.sqrt(norm_squared(selected - native_error) / energy)
        if conversion_error > 1e-11:
            raise RuntimeError("Residual did not survive aligned conversion")
        if not np.any(native_error):
            selected.fill(0)
    else:
        selected = approximation

    raw_rms = math.sqrt(norm_squared(selected) / len(selected))
    gain = reference_rms / raw_rms if raw_rms else 1.
    output = (selected * gain).astype("<f4")
    if not np.isfinite(output).all():
        raise RuntimeError("RMS matching produced a non-finite waveform")
    metrics = {
        "fit": measured_fit,
        "workingRateFit": 1 - norm_squared(comparator - generated) / norm_squared(comparator),
        "exportReferenceCorrelation": (float(np.dot(output, reference)) /
                                       math.sqrt(norm_squared(output.astype(np.float64)) * energy)
                                       if raw_rms else None),
        "steps": steps, "phaseBefore": phase_before, "phaseAfter": phase_after,
        "reflected": reflected, "attackErrorRms": math.sqrt(attack_loss / attack_frames),
        "referenceRms": reference_rms, "unmatchedRms": raw_rms,
        "exportRms": math.sqrt(norm_squared(output.astype(np.float64)) / len(output)),
        "rmsGain": gain, "exactNull": raw_rms == 0,
        "nearNull": 0 < raw_rms < reference_rms * 1e-6,
        "clipSamples": int(np.count_nonzero(np.abs(output) > 1)),
        "peak": float(np.abs(output).max()),
        "residualConversionRelativeError": conversion_error,
    }
    if loop is not None:
        start, end = loop
        # A native full-wave loop uses an exclusive end and has no guard frame.
        end = min(end, len(reference) - 1)
        metrics.update(referenceGuardJump=float(abs(reference[end] - reference[start])),
                       exportGuardJump=float(abs(output[end] - output[start])),
                       exportSeamSlopeDifference=float(abs(
                           (output[end] - output[end - 1]) - (output[start + 1] - output[start]))))
    return FittedWave(output, generated, metrics)
