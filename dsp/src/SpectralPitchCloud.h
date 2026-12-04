// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <complex>
#include <cstddef>

namespace qnd::mitfx {
// Independent, fixed-storage, reduced-rate STFT octave pair. Private helper.
// Sqrt-Hann, quarter-window hop: a tight frame with synthesis scale 1/2.
// Up maps bins injectively; down combines pairs with 1/sqrt(2) weighting.
// Magnitude mapping is non-expansive in spectral energy before synthesis.
class SpectralPitchCloud {
public:
    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    std::array<double,2> processSample(double) noexcept;
    static constexpr std::size_t fftSize=1024,hop=256,maxTaps=513;
private:
    using Complex=std::complex<double>;
    void fft(bool inverse) noexcept;
    std::array<double,2> lowSample(double) noexcept;
    void frame() noexcept;
    std::array<Complex,fftSize> work_{};
    std::array<Complex,fftSize/2> roots_{};
    std::array<std::size_t,fftSize> reversed_{};
    std::array<double,fftSize> window_{},input_{};
    std::array<double,fftSize/2+1> lastPhase_{};
    std::array<double,fftSize/2+1> analysisMagnitude_{},analysisFrequency_{};
    std::array<std::size_t,fftSize/2+1> peaks_{};
    std::array<std::array<double,fftSize/2+1>,2> phase_{},magnitude_{},frequency_{};
    std::array<std::array<double,fftSize>,2> output_{};
    std::array<double,maxTaps> fir_{},decimator_{};
    std::array<std::array<double,33>,2> interpolator_{};
    std::size_t divisor_{4},tapCount_{129},decimatorPosition_{},interpolatorPosition_{},ratePhase_{};
    std::size_t inputPosition_{},outputPosition_{},hopPosition_{};
};
}
