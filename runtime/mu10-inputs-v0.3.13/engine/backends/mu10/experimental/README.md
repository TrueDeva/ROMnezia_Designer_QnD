# MU-10 experimental ROM-reference backend

This is an opt-in, non-canonical experiment. It does not alter or register the
canonical `gehenna.yamaha.mu10` identity-only backend. It currently prepares a
bounded bank 0/program 0, piano wave 37 route for keys 48, 57â€“62, and 72:
keys 48, 57, 62, and 72 use singleton records, while keys 58â€“61 share a
record. It also prepares five bank 0/program 68 Oboe sample zones covering
keys 36â€“96 from rows `0x0492D0`, `0x0492E0`, `0x0492F0`, `0x049300`, and
`0x0491C0`. Formats `0xDB` and `0xD7` use the compressed decoder; format `0x40`
uses 12-bit packed reads. A fresh-reset MAME run captures a pitch word for
every key in the observed range, and the renderer uses each captured word's
MAME-model step directly. Keys outside the observed range remain silent. The
factory is exposed by
`include/mu10_experimental_backend.h`; the QnD wrapper/build still needs to
integrate that factory before this is playable in QnD.

## Frozen input and derivation

The input must match ADEL's exact v0.05 software-reference pair:

| Image | Bytes | SHA-256 |
|---|---:|---|
| `xs289a0.ic07` control | 524,288 | `e02a5b068e44cf4d50726986a9cddfd7e5f0955f79ed89a707536cbb1a5a513d` |
| `xr709a0.ic11` wave | 4,194,304 | `9756a9371d3c057b6fd7e1d6716c5e31fac9515356d056ab1ce651306a53ace9` |

The control image is lane-transformed and must produce SHA-256
`596c6b3ed632dc013aaa747f817cf65c7e96ba2d74a1aa9a50cf09f6da7281d8`.
No ROM or decoded sample payload is stored in this source tree.

The five bounded rows are:

| Keys | Transformed row | Start | Loop | Wave address | Format |
|---|---:|---:|---:|---:|---:|
| 48 | `0x0475c0` | `0x4dfa` | `0x49ab` | `0x090ff8` | `0xd7` |
| 57 | `0x0475e0` | `0x4dc8` | `0x4b3c` | `0x0a4790` | `0xd7` |
| 58â€“61 | `0x0475f0` | `0x5270` | `0x3fa3` | `0x0ae540` | `0xd2` |
| 62 | `0x047600` | `0x51d1` | `0x42ac` | `0x0b76b8` | `0xdf` |
| 72 | `0x047620` | `0x3191` | `0x2fae` | `0x0c4b76` | `0xdb` |

These are bounded software-reference row joins, not a complete selector
implementation. For keys 58â€“61 on the central row, MAME traces expose helper inputs
`FB15/FB79/FBDD/FC41`, converted words `F7BB/0419/0457/0499`, and MAME-model
Q15 steps `3DD8/4190/4570/4990`. For singleton keys 48, 57, 62, and 72, the
implementation uses captured staged words `0458`, `0499`, `F7BB`, and `0456`;
it does not extend the central accumulator rule to those records. The C11
implementation reuses the ROM-table word converter for keys 58â€“61 and applies
the pinned MAME SWP00 step equation. This reproduces bounded software-reference
cases; it does not establish physical SWP00 pitch units or an MU-10 silicon
law. The key-zone evidence is recorded in
`research/notes/yamaha-mu10-qnd-pitch-zone-v1.md`.

The pitch-step path preserves the full unsigned 32-bit Q15 phase increment.
This matters for captured Oboe keys 87â€“96: words `0x2483` through `0x2797`
produce steps `0x120C0` through `0x1E5C0`. Earlier 16-bit storage discarded
the whole-sample increment and rendered the upper zone at the wrong pitch.
Boundary checks now compare all ten captured words in that range against the
full MAME software-reference expression. This correction remains software-
reference evidence and does not establish physical SWP00 behavior.

The first Oboe slice uses transformed control row `0x0492E0` for keys 62â€“69.
The row is `00 4F F9 00 01 C0 00 00 38 1C 9C 22 40 00 3E 45`; the bounded
MAME program-68 sweep selected it for all eight keys, and its row fields were
joined to the captured SWP writes. Format `0x40` selects MAME's 12-bit path.
Preparation decodes that exact wave-ROM interval outside the render callback.
The captured key-68 pitch word is `0xF7E8` (MAME comparator step `0x3F40`);
each key's independently captured pitch word is now used directly.
This Oboe implementation does not claim the full 0â€“127 program range,
physical SWP00 pitch units, native SWP00 envelope/volume behavior, or hardware
parity. It now applies the bounded MAME software-reference envelope and exact
SWP00 attenuation arithmetic to captured Oboe attack/release and GLO register
values. This replaces the generic quadratic velocity curve and empirical
release curve for Oboe only; the piano experiment retains its earlier model.
Its filter uses per-velocity Q/K words captured from Oboe firmware writes at
key 68, adjusted by the observed per-key deltas.
Full 1â€“127 sweeps cover each distinct key-offset class and neighboring row
anchors; the remaining keys have five-velocity grid coverage. This is a
MAME software-reference filter path, not a native SWP00 law. The Q/K evidence
and unresolved gain interpretation are recorded in
the retained private evidence. Its
hash-bound offline selection and render evidence is recorded in
`research/notes/yamaha-mu10-qnd-oboe-program68-v1.md`.
The additive per-key Q/K construction exactly matches all 305 captured
key/velocity grid points; comparison identities and limits are in
`research/notes/yamaha-mu10-qnd-oboe-qk-grid-reconciliation-v1.md`.

The fixed renderer pool holds 32 note voices, matching the MU-10 32-note limit
for this one-part Oboe route and the 32-record pressure scan. Its 33rd-note
replacement still uses the existing age-based QnD approximation; it does not
claim the firmware's unresolved record-selection policy.

The Oboe GLO byte is captured at all 127 velocities for key 68. The five-point
key/velocity grid shows a zero-byte offset for keys 36â€“86 and `+4` for keys
87â€“96. Firmware writes attack speed/level `0x7F/0x00` below key 87 and
`0xE0/0xFF` from key 87; both ranges initialize decay at `0x22/0x00`. A fresh
note-off sweep across keys 36â€“96 writes target `0xFF`, with speed `0xCC` for
keys 36â€“86 and `0xD0` for keys 87â€“96. The C11 envelope follows the pinned
MAME `interpolation_step`, envelope-state and `volume_apply` equations at a
44.1 kHz device clock, adapted to host sample rate with a fractional clock
accumulator. This remains software-reference behavior, not an independently
measured silicon law. The register distinction is `0x4005C0` GLO versus
`0x4005C1` PAN. Evidence and limits: `research/notes/yamaha-mu10-qnd-oboe-glo-envelope-v1.md`.
The complete program-68 key/velocity matrix now has fresh 1â€“127 sweeps for all
61 keys. The 7,747 observed GLO bytes match the key-68 C11 curve plus the
key-specific offset at every point. The same captures expose both Q/K bytes;
7,686 of 7,747 words matched before correcting the key-68 curve's velocity-101
entry from `0x069A` to `0x068A`. The corrected C11 curve matches all 7,747 Q/K
words across keys 36â€“96. These remain pinned MAME software-reference register
matches, not native SWP00 or hardware claims. See
`research/notes/yamaha-mu10-qnd-oboe-full-velocity-matrix-v1.md`.
For the observed `0x7F/0x00` attack (keys 36â€“86), MAME's timed-attack branch
advances its internal level while returning zero attenuation until the
`0x800` threshold. The renderer now consumes each per-voice step return as the
attenuation value; the v1 implementation's output attenuation mismatch was
corrected. See `research/notes/yamaha-mu10-qnd-oboe-glo-envelope-v2.md`.
Across the 305-case key/velocity grid, SWP00 writes dry send `0x00` at
slot-relative `0x400541`; the renderer includes that captured dry-send term in
its attenuation sum. The adjacent captured sends are reverb `0x1B`, chorus
`0xFF`, and variation `0xFF`; the QnD path remains dry-only and does not render
those effect sends. Evidence: `research/notes/yamaha-mu10-qnd-oboe-dry-send-v1.md`.

The lower Oboe zone uses transformed control row `0x0492D0` for keys 36â€“61.
The offline selection sweep covered those keys; the register capture for its
first key wrote pitch bytes `D7 1C` and matched format `0xDB`. Preparation
decodes and validates the row's packed sample and carried-state loop from the
exact wave ROM. All keys 36â€“61 now use their individually captured
MAME-model pitch words and comparator steps. Native SWP00 equivalence remains
unresolved. Details are recorded in
`research/notes/yamaha-mu10-qnd-oboe-program68-low-zone-v1.md`.

The remaining three selected rows are prepared: `0x0492F0` for keys 70â€“75
(`0xD7`), `0x049300` for keys 76â€“86 (`0x40`), and `0x0491C0` for keys 87â€“96
(`0x40`). Separate fresh-reset MAME runs bind row selection, format and pitch
anchor in the same execution at keys 70 (`0xF656`), 76 (`0xF647`) and 87
(`0x2483`). An isolated fresh-reset capture was then run for every key 36â€“96;
all per-key pitch words are now used directly. The 12-bit zones use bounded
MAME-model packed reads; the compressed row must pass a carried-predictor loop
check during preparation. The exact-ROM engine test renders every Oboe key
36â€“96 and confirms keys 35 and 97 are silent. Per-key capture evidence is
recorded in `research/notes/yamaha-mu10-qnd-oboe-program68-pitch-matrix-v1.md`.
Row selection and original anchor evidence remain in
`research/notes/yamaha-mu10-qnd-oboe-program68-high-zones-v1.md`.
The current source used to cross-check the DPCM and stream equations is MAME
`swp00.cpp`, SHA-256
`1ac59f588579f6b819d54e57a5c03792cb8bccf935998930ab1d4181cd98639b`.
MAME is development-time reference material only; it is not linked or invoked
by the backend at runtime.

The bounded DPCM byte window is `[0x0a92d1, 0x0b24e4)` in the wave image:
the source starts at `address + 1 - startOffset` and contains
`startOffset + loopLength` bytes. Preparation decodes this interval off the
audio thread and retains immutable PCM.

The later, focused joined branch/record trace is
the retained private evidence.
On its retained XG-reset key-64 event, the mode-1 path fell through at the
first branch, took the second branch target, then read record pointer
`0x00601880` with bytes `+5/+6/+7 = 5F/5F/7F`. Its SWP write watchpoint yielded
zero hits, so this run does not independently bind those record bytes to SWP
writes. The stronger same-run reconciliation for the bounded program-0/key-64
route is documented in
`research/notes/yamaha-mu10-row23-mode1-same-run-pointer-scale-reconciliation-v1.md`:
it joins the selected pointer and `+5/+6` bytes through the table lookups to
modeled aperture writes `0x400540 <- 0x22` and `0x400580 <- 0xFF`, with the
lookup indices also observed in the MAME CPU model. The zero-hit watchpoint is
therefore a failed redundant replication, not an unresolved join for that
route. Its specific SWP watchpoint method remains parked after two attempts;
the bounded reconciliation does not establish public control names, general
selector behavior, or native SWP00 laws.

## Explicit approximation ledger

| Behavior | Current experiment | Not established |
|---|---|---|
| Sample identity | Five bounded wave 37 rows for program 0, keys 48, 57â€“62, and 72 | Complete program/key/velocity selector and all zones |
| DPCM | Bounded MAME-model predictor/scale recurrence, decoded during prepare | Native SWP00 silicon arithmetic/interpolation |
| Low-pass filter | Per-voice C11 Chamberlin filter using pinned MAME SWP00 equations and captured Oboe per-velocity/per-key Q/K words; the per-key offset construction matches all 305 retained five-velocity grid cases | Native SWP00 transfer law, device-clock equivalence, and physical confirmation |
| Loop | Preparation carries the DPCM predictor through the first loop and accepts a repeated loop only when state returns exactly; renderer switches to that steady loop on first wrap | Other loops, physical chip state, and unverified sample-specific loop adjustment |
| Pitch | Keys 58â€“61 use the ROM-table word converter and bounded MAME-model steps; keys 48/57/62/72 use captured staged words; experimental Â±2-semitone bend and host clock scaled from 44.1 kHz | Other keys, physical SWP00 pitch law/clock, and bend range |
| Velocity | Program 0 retains its provisional squared-amplitude curve; Oboe uses the 127-entry key-68 GLO curve plus the measured per-key offset. Twelve full 1â€“127 velocity sweeps match that curve at anchor keys; a five-velocity grid covers all 61 Oboe keys | Native velocity/volume law, intermediate-velocity offsets at the other 49 keys, and velocity layers |
| Note release | Program 0 retains the empirical H1 release profiles; Oboe uses captured attack/decay/note-off register bytes and pinned MAME envelope equations at an adapted 44.1 kHz device clock | Native SWP00 envelope law, sample-clock phase, and physical timing |
| Pan | C11 decodes per-side SWP00 software-reference attenuation. Oboe voices retain the isolated-note PAN byte `0x22`; byte `0x00` is representable, but the renderer does not map firmware record identities to PAN values. Channel CC10 remains linear balance. Sequences show record indices 30/31 writing `0x00`, while other observed indices write `0x22` | Released-index fixtures select the lower of records 4 and 7 regardless of Note-Off order. Under 34-held-note pressure, keys 68/69 enter `0x4080 â†’ 0x673A â†’ 0x6A64` class 2 â†’ `0x68FE`, which scans 32 records and selects index 1 / pointer `0x603AF6` / slot `0x02` for both. v7 static decode shows multiple candidate checks and comparisons; the v4 MAME capture did not observe the internal comparison branches, so the 33rd-note tie-break and native SWP00 law remain unresolved. The renderer now has 32 note slots, but its replacement rule is still QnD age-based. See `research/notes/yamaha-mu10-qnd-oboe-pan-source-v7.md`, `research/notes/yamaha-mu10-qnd-oboe-allocator-fallback-v2.md`, `research/notes/yamaha-mu10-qnd-oboe-voice-capacity-v1.md`, and `research/notes/yamaha-mu10-qnd-oboe-pan-source-v8.md` |
| Effects | Dry only | Native effect routing and algorithms |
| Mod wheel / SysEx | Not implemented | The tested firmware path initializes object `+0x1F` from ROM as centered `0x40` and contributes zero in the retained fixture; other states and any sound-chip/audio consequence remain unresolved. |

The paired H1 recheck found the same low-velocity centroid gap in both Note-Off
encodings, while spectral cosine and relative velocity level favor retaining
the current filter candidate. It did not justify coefficient or blend changes;
see `research/notes/yamaha-mu10-qnd-filter-h1-repeatability-v1.md`.

The key-72 release now has a bounded QnD tail candidate: after 280 ms, its
release time constant changes to 210 ms. Two Note-Off encodings within one H1
session independently selected 280â€“290 ms breakpoints and 195â€“260 ms tails;
each candidate transferred to the other encoding with about 2.1 dB RMSE, down
from 5.6â€“7.1 dB for the prior single exponential. This improves that measured
case; the profile remains an empirical single-session fit. Other keys keep
their prior profile. The decision and limits are in
`research/notes/yamaha-mu10-qnd-key72-release-tail-candidate-v2.md`. A fresh
offline render and same-render no-tail counterfactual reduced key-72 release
RMSE from 7.12/5.61 dB to 1.78/1.65 dB on those same two trials; this confirms
the implementation effect on the retained trials. Independent hardware
validation remains open.

The filter Q/K values come from full 1â€“127 velocity sweeps at keys 48, 60,
and 72, plus 24 fresh-reset MAME cases across all eight mapped keys
(48, 57â€“62, 72) at velocities 32, 80, and 112. The sampled Q/K words and
speed match across every mapped key; keys 57â€“62 remain extrapolated outside
those three velocities. GLO is two codes above key 60 for keys 48, 57, and
72, while keys 58â€“62 match it; the code keeps the squared-velocity amplitude
model independent from these GLO writes. Filter state is stepped at host rate,
whose relationship to the device clock is not established. The spot-check
receipt is `research/notes/yamaha-mu10-filter-mapped-key-spot-check-v1.md`.

The implemented subset treats CC121 as a partial reset of this renderer's
current controls. It recenters pitch bend on sounding voices; modulation/reset
semantics beyond the explicitly handled controls remain incomplete. Since the
29 October 2026 Oboe CC1 matrix and pinned MAME SWP00 equations, the
Experimental Oboe path also has a bounded CC1 pitch-LFO implementation. The
firmware maps CC1 through `floor(value*10/128)` and a ten-entry depth table;
the renderer reproduces the pinned MAME 22-bit counter, triangle fold,
`0x6F` speed and signed frequency-modulation calculation in C11. This is a
software-reference implementation only. Its per-note slot mapping, phase
initialization and key/velocity generality are not established as native MU-10
behavior. The matrix is nine keys by three velocities, not the full Oboe grid.
See `research/notes/yamaha-mu10-row21-cc1-field1f-table-source-join-v1.md`,
the QnD Oboe integration handoff, and the hash-pinned matrix receipt there.
CC121's treatment of modulation remains unresolved.

The descriptor uses a distinct `gehenna.yamaha.mu10.experimental.mame-reference`
identity and explicitly labels this as software-reference only. It makes no
native-device, physical-custody, or parity claim. Do not promote it into the
canonical registry based on these tests.

## Build and checks

Builds and validation outputs belong under the registered project output root,
for example the retained private evidence.
The standalone CMake project sets C11/C++20 and keeps its test option separate
from ADEL's `BUILD_TESTING` setting. Current contracts cover DPCM vectors,
saturation/bounds, stable/unstable carried-loop state, note-on/off,
velocity-zero note-off, sustain, panic, invalid batch atomicity, mapped pitch
rates, and an optional real-ROM prepare/render boundary test.

To include the external ROM smoke test, run
`romnezia_mu10_experimental_engine_tests.exe` with the directory containing the
two exact ROM files as its sole argument. The ROM files remain external and
must not be copied into Git. The ROM-backed check confirms program-0 piano
rendering for keys 48, 57â€“62, and 72 with its five unassigned boundary keys
silent, plus program-68 Oboe rendering for every key 36â€“96 while keys 35 and 97
remain silent. A synthetic-sine contract separately checks that each
mapped Q15 step changes rendered phase progression. These tests do not
confirm QnD application integration or hardware parity; see
`research/notes/yamaha-mu10-qnd-pitch-zone-v2.md`.

## v0.3.10 upper-key software-reference extension

The v0.3.10 QnD capsule extends the program-68 Oboe key map from 36â€“96 to 36â€“107. Keys 87â€“97 use the captured row at transformed control offset 0x0491C0; keys 98â€“107 use row 0x0491D0 (format 0x43, packed 12-bit samples, start 0x09E8, loop length 0x40, wave address 0x1C950A). Per-key pitch words, full 32-bit MAME-model increments, Q/K offsets and the GLO offset transition at key 98 are kept as explicit captured software-reference data. The format-derived fractional loop adjustment follows the pinned MAME SWP00 model. These facts do not establish native ASIC arithmetic or hardware parity. The prior v0.3.9 capsule and its lock remain unchanged.
## v0.3.11 low-key software-reference extension

The v0.3.11 QnD capsule extends the captured program-68 Oboe map down to MIDI key 12. Fresh-reset MAME captures for every key 12-35 select row 0x0492D0 / format 0xDB, the same descriptor as keys 36-61. They share start 0x03BD, loop length 0x50, and wave address 0x1C992E. Full-width software-reference pitch words and increments are retained per key. A 120-case five-velocity grid found constant offsets from the key-68 Oboe curves: GLO 0 and Q/K -160 for every key 12-35. These observations support a QnD software-reference mapping; they do not assert native SWP00 behavior or physical parity.

## v0.3.12 pitch-vector initialization correction

The v0.3.11 `PianoPcmZone` defaulted `pitchStepsQ15` to `{0x4570}`. Oboe zone construction appended the captured per-key steps, leaving the synthetic value at index zero and shifting all lookup indices. For example, key 62 was rendered with `0x4570` instead of its captured MAME-reference increment `0x2CC0`, producing the observed approximately 427 Hz output instead of the MAME software-reference output near 294 Hz. v0.3.12 defaults the vector to empty so each zone's first appended key step occupies index zero. The regression covers this initializer/append contract. This is a software-reference renderer correction, not native-device or parity evidence.


## v0.3.13 settled Oboe pitch-register capture

Fresh-reset, one-note-per-process MAME captures now bind the settled recurring SWP00 pitch-register write (PC `0x04D72A`) for every mapped Oboe key 12–107. The selected row's first pitch word can differ from the value subsequently maintained by the firmware updater. The v0.3.13 per-key table uses the settled software-reference word and its corresponding MAME comparator step. Across 96 keys, 75 settled words differ from the initial write; keys 87–107 remain unchanged. For key 62, the initial `0xF598` / step `0x2CC0` is replaced by `0xF5F8` / step `0x2FC0`, which accounts for the measured D4 pitch gap in the MAME software model. The capture is provider-disabled with audio/video off and is not physical SWP00 or hardware evidence. Exact per-key values are pinned in `data/oboe-settled-pitch-register-map-v1.json`; the independent D: capture receipt and trace are referenced there.

### Settled key-68 pitch guard clarification (v0.3.13)

The earlier key-68 reference above (`0xF7E8` / `0x3F40`) describes the initial
selected-row setup write. It is retained as historical provenance, not the
current settled root. The settled census records key 68 as `0x0439` / `0x4390`;
the runtime root and row-anchor guards use settled words for keys 68, 70 and
76. Do not mix initial setup words with the recurring firmware-maintained
pitch-register map.
