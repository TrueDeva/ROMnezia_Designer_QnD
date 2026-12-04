"""Carry the optional Audio-Warhol recipe through the bank preparers."""

from functools import partial
from hashlib import file_digest, sha256
from pathlib import Path


_STRENGTHS = ("light", "medium", "collapse")
# Dispatch and receipts changed when the new method was added. Standard keeps
# the exact tool identities of the v0.4.63 synthesis path for cache reuse and
# the Canvas and Virtual Bank per-wave seeds.
_STANDARD_TOOLS = {
    "CanvasFullNoiseFit.py": "c7f723fdd7b3638e9139e099c92a104b14da391d145e1069bb4b669ba830b412",
    "CanvasNoiseFit.py": "364191ed13c4c6e1d67ef814e59da1a12c676e34142418bc720e78218263abbc",
    "Plan-CanvasWaveFits.py": "7564d347f509730504604265bfc16b31721b27387cec341335c2316a2810ff95",
    "Prepare-CanvasFullGeneratedLibrary.py": "5c22badf40b818b8e5017bc86f79315973452069329b33fbbd49a375d9538d90",
    "Prepare-CanvasGeneratedLibrary.py": "c57dfbfd70d5a76259e91adf2158032b176e84e2260417c68b654f26de9b2632",
    "Prepare-Gm98GeneratedLibrary.py": "a47f05911bfc1d435a096249f2a601a8fe84ae39eff89ccb3785d01d9b9b9a2e",
    "Prepare-Mt32GeneratedLibrary.py": "30231a6c3dfc41e8455e55758656465b2e742812a1992f94d3eb13ed944d9ee4",
    "Prepare-Mu10GeneratedLibrary.py": "eeae41bd82a95dbc07d410e8c986004e655a6b71b6e3fe329f75094c679581b6",
    "Prepare-Sc55GeneratedLibrary.py": "d64089789a6ff72be9cbf5c857902fe94d4ae46229bc5e387028aaa72ee229f6",
    "Prepare-VirtualBankFullGeneratedLibrary.py": "6faac5eadadba740434925d27c91c6cc488243ea4a56bc50e413459d2927c3ea",
    "Prepare-VirtualBankGeneratedLibrary.py": "37b78d847ac1a908e8d784c1e541178ef12e91e1783f214cd1743ee7322cdfd0",
    "VirtualFullNoiseFit.py": "963a53507a378676e2788967e5a56c17d59ad94f606425074096b29609ef0588",
}


def tool_digest(path, recipe=None):
    path = Path(path)
    if recipe is None and (previous := _STANDARD_TOOLS.get(path.name)) is not None:
        return previous
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def add_arguments(parser):
    parser.add_argument("--audio-warhol-techniques", type=int, choices=range(1, 8),
                        help="Bitmask of Detail (1), Missing Ink (2), and Short Fit (4)")
    parser.add_argument("--audio-warhol-strength", choices=_STRENGTHS)


def recipe_from_args(args):
    techniques = getattr(args, "audio_warhol_techniques", None)
    strength = getattr(args, "audio_warhol_strength", None)
    if techniques is None and strength is None:
        return None
    if type(techniques) is not int or techniques not in range(1, 8) or strength not in _STRENGTHS:
        raise ValueError("Audio-Warhol requires a technique mask from 1 to 7 and a strength.")
    return {"version": 1, "techniques": techniques, "strength": strength}


def recipe_options(recipe):
    if recipe is None:
        return ()
    return ("--audio-warhol-techniques", str(recipe["techniques"]),
            "--audio-warhol-strength", recipe["strength"])


def fitter(standard, recipe, *, split_frames=()):
    if recipe is None:
        return standard
    from AudioWarhol import fit_wave

    return partial(fit_wave, techniques=recipe["techniques"], strength=recipe["strength"],
                   split_frames=split_frames)


def wave_receipt(output_points, output_bytes):
    return {"outputFloat32Sha256": sha256(output_points.tobytes()).hexdigest(),
            "outputWaveSha256": sha256(output_bytes).hexdigest()}
