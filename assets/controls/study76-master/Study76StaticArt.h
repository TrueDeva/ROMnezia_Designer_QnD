// SPDX-License-Identifier: AGPL-3.0-only
// Study 76 crop and marker registration. Regenerate with static_header.py.
#pragma once

namespace qnd::study76::art {
struct Rect { float x1, y1, x2, y2; };

inline constexpr Rect volumeDrag {0.377022654f, 0.675247525f, 0.656957929f, 0.741089109f};
inline constexpr Rect rmsLeftNegative {0.037216828f, 0.640099010f, 0.323624595f, 0.722277228f};
inline constexpr Rect rmsRightNegative {0.676375405f, 0.640099010f, 0.962783172f, 0.722277228f};
inline constexpr Rect limiterLower {0.295250720f, 0.919306940f, 0.313163430f, 0.931105630f};
inline constexpr Rect limiterRaise {0.706119190f, 0.919306940f, 0.724031910f, 0.931105630f};
inline constexpr Rect limiterReset {0.139911080f, 0.922088930f, 0.195987920f, 0.929672780f};

// The two strokes and their gap in each bottom row, projected together.
inline constexpr Rect outputLeftBottom {0.203010730f, 0.642506670f, 0.349672110f, 0.649146080f};
inline constexpr Rect outputRightBottom {0.650327850f, 0.642506670f, 0.796989230f, 0.649146080f};
inline constexpr Rect reductionLeftBottom {0.364338250f, 0.642506670f, 0.412003170f, 0.649146080f};
inline constexpr Rect reductionRightBottom {0.587996830f, 0.642506670f, 0.635661710f, 0.649146080f};
inline constexpr float sourceRowPitch = 0.010535020f;
}
