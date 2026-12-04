#pragma once

namespace qnd::midi {
// Append only. Positions are used in DAW session state.
enum class LayerControl {
    gain, pan, tune, velocity,
    tvaAttack, tvaDecay, tvaRelease, tvfAttack, tvfDecay, tvfRelease, cutoff, resonance,
    tone, drive, geometry, echo, warbler, octaver, count
};
struct LayerFeedback {
    LayerControl control;
    int layer;
    bool waiting;
};

enum class Encoding : int { absolute, relative1, relative2, relative3 };
enum class Takeover : int { jump, pickup };

struct Binding {
    int cc = -1;
    Encoding encoding = Encoding::absolute;
    Takeover takeover = Takeover::jump;
};

constexpr int encode(Binding binding) noexcept {
    const int encoding = static_cast<int>(binding.encoding);
    const int takeover = static_cast<int>(binding.takeover);
    if (binding.cc < 0 || binding.cc > 127 || encoding < 0 || encoding > 3
        || takeover < 0 || takeover > 1)
        return -1;
    return binding.cc | (encoding << 7) | (takeover << 9);
}

constexpr Binding decode(int packed) noexcept {
    if (packed < 0 || packed > 0x3ff) return {};
    return {packed & 127, static_cast<Encoding>((packed >> 7) & 3),
            static_cast<Takeover>((packed >> 9) & 1)};
}

constexpr int relativeDelta(Encoding encoding, int value) noexcept {
    if (value < 0 || value > 127) return 0;

    switch (encoding) {
        case Encoding::absolute: return 0;
        case Encoding::relative1:
            return value >= 61 && value <= 67 ? value - 64 : 0;
        case Encoding::relative2:
            if (value == 64) return 0;
            return value > 64 ? value - 128 : value;
        case Encoding::relative3:
            return value >= 13 && value <= 19 ? value - 16 : 0;
    }
    return 0;
}

struct Pickup {
    constexpr void reset() noexcept {
        previous = -1;
        latched = false;
    }

    constexpr bool accepts(int ccValue, float targetNormalized) noexcept {
        if (ccValue < 0 || ccValue > 127) return false;
        if (latched) return true;
        if (!(targetNormalized >= 0.0f && targetNormalized <= 1.0f)) return false;

        const float target = targetNormalized * 127.0f;
        const float current = static_cast<float>(ccValue);
        const float last = static_cast<float>(previous);
        const bool near = current >= target - 0.5f && current <= target + 0.5f;
        const bool crossed = previous >= 0 && ((last < target && current > target)
                                               || (last > target && current < target));
        previous = ccValue;
        latched = near || crossed;
        return latched;
    }

private:
    int previous = -1;
    bool latched = false;
};

} // namespace qnd::midi
