"""Fit 4x seeded noise while withholding selected native-wave observations."""

import hashlib
import json
import math

import numpy as np

import Gm98NoiseFit as core


RECIPE_VERSION = 1
DETAIL = 1
MISSING_INK = 2
SHORT_FIT = 4
STRENGTHS = {
    "light": (1, .20, .95),
    "medium": (3, .45, .70),
    "collapse": (5, .75, .30),
}
BLOCK_SIZE = 256
HAAR_SCALE = math.sqrt(.5)


def recipe_settings(techniques, strength):
    if type(techniques) is not int or not 1 <= techniques <= 7 or strength not in STRENGTHS:
        raise ValueError("Audio-Warhol requires at least one valid technique and a valid strength")
    return {"version": RECIPE_VERSION, "techniques": techniques, "strength": strength}


class RetainedObservations:
    """Orthogonal Haar projection, batched by consecutive equal-size blocks."""

    def __init__(self, frames, loop, rng, techniques, strength, split_frames=()):
        levels_to_drop, ink_to_drop, _ = STRENGTHS[strength]
        self.groups = []
        self.count = frames
        self.ink_groups = self.ink_groups_withheld = 0
        if not techniques & (DETAIL | MISSING_INK):
            return
        boundaries = sorted({0, frames, *(loop or ()), *split_frames})
        blocks = []
        for start, end in zip(boundaries, boundaries[1:]):
            while start < end:
                width = min(BLOCK_SIZE, 1 << ((end - start).bit_length() - 1))
                count = (end - start) // width
                stop = start + count * width
                blocks.append((slice(start, stop), count, width))
                start = stop
        if techniques & MISSING_INK:
            # Derive an independent mask stream without advancing the noise RNG.
            state = json.dumps(rng.bit_generator.state, sort_keys=True,
                               separators=(",", ":")).encode("utf-8")
            mask_seed = hashlib.sha256(b"QnD Audio-Warhol Missing Ink v1\0" + state).digest()
            mask_rng = np.random.Generator(np.random.PCG64(int.from_bytes(mask_seed, "little")))
            self.ink_groups = sum(count * (width.bit_length() - 1) for _, count, width in blocks)
            self.ink_groups_withheld = round(ink_to_drop * self.ink_groups)
            # Rank the same groups at every strength, independent of Detail.
            selected_groups = np.ones(self.ink_groups, dtype=bool)
            rank = np.argsort(mask_rng.random(self.ink_groups), kind="stable")
            selected_groups[rank[:self.ink_groups_withheld]] = False
        offset = 0
        for section, count, width in blocks:
            levels = width.bit_length() - 1
            keep = np.ones((count, width), dtype=bool)
            if techniques & MISSING_INK:
                stop = offset + count * levels
                selected = selected_groups[offset:stop].reshape(count, levels)
                offset = stop
            else:
                selected = np.ones((count, levels), dtype=bool)
            if techniques & DETAIL:
                selected[:, :levels_to_drop] = False
            for level in range(levels):
                half = width >> (level + 1)
                keep[:, half:2 * half] = selected[:, level, None]
            self.count -= keep.size - int(np.count_nonzero(keep))
            if not keep.all():
                self.groups.append((section, keep))

    def project(self, wave):
        if not self.groups:
            return wave
        result = wave.copy()
        for section, keep in self.groups:
            values = result[section].reshape(keep.shape)
            width = values.shape[1]
            span = width
            while span > 1:
                left = values[:, :span:2].copy()
                right = values[:, 1:span:2].copy()
                half = span // 2
                values[:, :half] = (left + right) * HAAR_SCALE
                values[:, half:span] = (left - right) * HAAR_SCALE
                span = half
            values[~keep] = 0.
            span = 2
            while span <= width:
                half = span // 2
                average = values[:, :half].copy()
                detail = values[:, half:span].copy()
                values[:, :span:2] = (average + detail) * HAAR_SCALE
                values[:, 1:span:2] = (average - detail) * HAAR_SCALE
                span *= 2
        return result


class SeamConstraints:
    """Keep the decimated waveform on the bank's original boundary constraints."""

    def __init__(self, reference, conversion, edges):
        rows = np.zeros((len(edges), reference.size))
        for row, (first, second) in zip(rows, edges, strict=True):
            if first != -1:
                row[first] = -1.
            row[second] = 1.
        self.target = rows @ reference
        self.guards = np.array([conversion.transpose(row) for row in rows])
        self.dual = np.linalg.solve(self.guards @ self.guards.T, self.guards)

    def align(self, generated):
        return core.quantize(generated + (self.target - self.guards @ generated) @ self.dual)

    def tangent(self, direction):
        return direction - (self.guards @ direction) @ self.dual


def solve(generated, reference, conversion, observations, seams, fit, progress):
    def gradient(error):
        direction = conversion.transpose(error)
        return seams.tangent(direction) if seams is not None else direction

    retained_reference = observations.project(reference)
    approximation = conversion.down(generated)
    error = retained_reference - observations.project(approximation)
    reference_norm = math.sqrt(core.norm_squared(retained_reference))
    initial_error = math.sqrt(core.norm_squared(error))
    full_target = min(initial_error, reference_norm * math.sqrt(1 - fit))
    target_error = full_target + (1 - progress) * (initial_error - full_target)
    # Account for the fixed grid at an exact or near-exact projected null.
    tolerance = max(math.sqrt(reference.size) / core.FIXED_SCALE, initial_error * 1e-12)
    target_loss = target_error * target_error
    loss = initial_error * initial_error
    direction = gradient(error)
    gradient_energy = core.norm_squared(direction)
    steps = 0
    while steps < core.MAX_FIT_STEPS and loss > (target_error + tolerance) ** 2:
        response = observations.project(conversion.down(direction))
        slope = float(np.sum(error * response))
        response_energy = core.norm_squared(response)
        if slope <= 0 or response_energy == 0 or gradient_energy == 0:
            break
        discriminant = slope * slope - response_energy * (loss - target_loss)
        step = ((loss - target_loss) / (slope + math.sqrt(discriminant))
                if discriminant > 0 else slope / response_energy)
        candidate = core.quantize(generated + step * direction)
        candidate_approximation = conversion.down(candidate)
        candidate_error = retained_reference - observations.project(candidate_approximation)
        remaining = core.norm_squared(candidate_error)
        if remaining >= loss:
            break
        generated, approximation, error = candidate, candidate_approximation, candidate_error
        loss = remaining
        steps += 1
        next_gradient = gradient(error)
        next_energy = core.norm_squared(next_gradient)
        direction = next_gradient + (next_energy / gradient_energy) * direction
        gradient_energy = next_energy
    achieved_error = math.sqrt(loss)
    possible = initial_error - full_target
    diagnostics = {
        "retainedCoefficients": observations.count,
        "initialRetainedErrorRms": initial_error / math.sqrt(reference.size),
        "targetRetainedErrorRms": target_error / math.sqrt(reference.size),
        "retainedErrorRms": achieved_error / math.sqrt(reference.size),
        "requestedProgress": progress,
        "achievedProgress": min(1., max(0., (initial_error - achieved_error) / possible)) if possible else 1.,
        "targetReached": achieved_error <= target_error + tolerance,
    }
    retained_fit = 1 - loss / reference_norm**2 if reference_norm else None
    return generated, approximation, retained_fit, steps, diagnostics


def fit_wave(reference, sample_rate, loop, fit, rng, mode, check_phase, *,
             seam_edges=None, conversion=None, techniques, strength, split_frames=()):
    """Fit the selected observations in 4x noise and export native float32 audio."""
    recipe = recipe_settings(techniques, strength)
    reference = np.asarray(reference, dtype=np.float64)
    if (reference.ndim != 1 or not reference.size or not np.isfinite(reference).all()
            or not 0 < fit < 1 or mode not in ("approximation", "residual")):
        raise ValueError("Invalid Audio-Warhol reference, fit or output")
    if loop is not None and not 0 <= loop[0] < loop[1] <= reference.size:
        raise ValueError("Invalid Audio-Warhol loop boundaries")
    split_frames = tuple(split_frames)
    if any(not 0 <= point <= reference.size for point in split_frames):
        raise ValueError("Invalid Audio-Warhol observation boundary")
    energy = core.norm_squared(reference)
    observations = RetainedObservations(reference.size, loop, rng, techniques, strength, split_frames)
    recipe.update(missingInkGroups=observations.ink_groups,
                  missingInkGroupsWithheld=observations.ink_groups_withheld)
    progress = STRENGTHS[strength][2] if techniques & SHORT_FIT else 1.
    if energy == 0:
        working_points = reference.size * core.FACTOR if conversion is None else conversion.size
        recipe.update(retainedCoefficients=observations.count, initialRetainedErrorRms=0.,
                      targetRetainedErrorRms=0., retainedErrorRms=0., requestedProgress=progress,
                      achievedProgress=1., targetReached=True)
        metrics = {
            "fit": 1., "retainedFit": None, "audioWarhol": recipe, "workingRateFit": 1.,
            "exportReferenceFit": 1., "exportReferenceCorrelation": None, "steps": 0,
            "phaseBefore": None, "phaseAfter": None, "reflected": False,
            "attackErrorRms": 0., "referenceRms": 0., "unmatchedRms": 0., "exportRms": 0.,
            "rmsGain": 1., "exactNull": True, "nearNull": False, "clipSamples": 0, "peak": 0.,
            "residualConversionRelativeError": 0. if mode == "residual" else None,
        }
        return core.FittedWave(np.zeros(reference.size, dtype="<f4"), np.zeros(working_points), metrics)

    standard_conversion = conversion is None
    if standard_conversion:
        conversion = core.Conversion(reference.size, loop)
    edges = seam_edges or ()
    if loop is not None and not edges and (standard_conversion or seam_edges is None):
        edges = ((loop[0], min(loop[1], reference.size - 1)),)
    edges = sorted({tuple(sorted(edge)) for edge in edges if edge[0] != edge[1]})
    seams = SeamConstraints(reference, conversion, edges) if edges else None
    reference_rms = math.sqrt(energy / len(reference))
    generated = core.quantize(rng.normal(0, reference_rms, conversion.size))
    recipe["startingNoiseSha256"] = hashlib.sha256(generated.astype("<f8", copy=False).tobytes()).hexdigest()
    if seams is not None:
        generated = seams.align(generated)
    generated, approximation, retained_fit, steps, diagnostics = solve(
        generated, reference, conversion, observations, seams, fit, progress)
    recipe.update(diagnostics)

    # Reflection around the full reference would put withheld detail back in the
    # generated waveform. Score phase without applying that correction.
    phase = core.phase_score(reference, approximation, loop) if check_phase else None
    attack_frames = min(len(reference), max(1, round(.01 * sample_rate)))
    native_error = reference - approximation
    comparator = conversion.lift(reference)
    conversion_error = None
    selected = approximation
    if mode == "residual":
        selected = conversion.down(comparator - generated)
        conversion_error = math.sqrt(core.norm_squared(selected - native_error) / energy)
        if conversion_error > 1e-11:
            raise RuntimeError("Audio-Warhol residual did not survive aligned conversion")
        if not np.any(native_error):
            selected.fill(0.)

    raw_rms = math.sqrt(core.norm_squared(selected) / len(selected))
    gain = reference_rms / raw_rms if raw_rms else 1.
    output = (selected * gain).astype("<f4")
    if not np.isfinite(output).all():
        raise RuntimeError("Audio-Warhol RMS matching produced a non-finite waveform")
    output_energy = core.norm_squared(output.astype(np.float64))
    metrics = {
        "fit": 1 - core.norm_squared(reference - approximation.astype("<f4")) / energy,
        "retainedFit": retained_fit,
        "exportReferenceFit": 1 - core.norm_squared(reference - output) / energy,
        "audioWarhol": recipe,
        "workingRateFit": 1 - core.norm_squared(comparator - generated) / core.norm_squared(comparator),
        "exportReferenceCorrelation": (float(np.dot(output, reference)) / math.sqrt(output_energy * energy)
                                       if raw_rms else None),
        "steps": steps, "phaseBefore": phase, "phaseAfter": phase, "reflected": False,
        "attackErrorRms": math.sqrt(core.norm_squared(native_error[:attack_frames]) / attack_frames),
        "referenceRms": reference_rms, "unmatchedRms": raw_rms,
        "exportRms": math.sqrt(output_energy / len(output)), "rmsGain": gain,
        "exactNull": raw_rms == 0, "nearNull": 0 < raw_rms < reference_rms * 1e-6,
        "clipSamples": int(np.count_nonzero(np.abs(output) > 1)),
        "peak": float(np.abs(output).max()), "residualConversionRelativeError": conversion_error,
    }
    if loop is not None and reference.size > 1:
        start, end = loop
        end = min(end, len(reference) - 1)
        metrics.update(referenceGuardJump=float(abs(reference[end] - reference[start])),
                       exportGuardJump=float(abs(output[end] - output[start])))
        if start < end:
            metrics["exportSeamSlopeDifference"] = float(abs(
                (output[end] - output[end - 1]) - (output[start + 1] - output[start])))
    return core.FittedWave(output, generated, metrics)
