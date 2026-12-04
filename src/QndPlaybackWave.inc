// Included by the build-local adapted sc88_dry_voice.h, inside its namespace.
// The rich preparation type and its points/deltas validation remain intact.
struct QndPlaybackWave {
  Sc88WaveDecodeError error{Sc88WaveDecodeError::none};
  std::vector<float> points;
  std::size_t loopStartPoint{};
  std::int64_t loopDeltaSum{};
  float predictorScale{1.0F / 131072.0F};
  std::uint8_t rootKey{};
  Sc88SamplePlaybackMode playbackMode{Sc88SamplePlaybackMode::unknown};
  bool absolutePcm{};
  std::size_t qndVscEnd{}, qndInitialPoint{};
  bool valid() const noexcept {
    return error == Sc88WaveDecodeError::none && !points.empty();
  }
};

template<class Destination>
inline void qndCopyWaveMetadata(Destination& out, const Sc88PreparedDryWave& in) noexcept {
  out.error=in.error; out.loopStartPoint=in.loopStartPoint;
  out.loopDeltaSum=in.loopDeltaSum; out.predictorScale=in.predictorScale;
  out.rootKey=in.rootKey; out.playbackMode=in.playbackMode;
  out.absolutePcm=in.absolutePcm; out.qndVscEnd=in.qndVscEnd;
  out.qndInitialPoint=in.qndInitialPoint;
}

// Control-thread boundary only. Validate the entire rich bank before moving
// any points. No recomputation, sample conversion or delta clearing workaround.
inline std::vector<QndPlaybackWave> freezeQndWaves(std::vector<Sc88PreparedDryWave>&& rich) {
  for(const auto& wave:rich)
    if(!wave.valid()) throw std::invalid_argument("Invalid rich wave at playback freeze");
  std::vector<QndPlaybackWave> playback;
  playback.reserve(rich.size());
  for(auto& wave:rich) {
    QndPlaybackWave out;
    qndCopyWaveMetadata(out,wave);
    out.points=std::move(wave.points);
    playback.push_back(std::move(out));
  }
  // Reclaim every delta allocation here, before publication, never in render.
  std::vector<Sc88PreparedDryWave>().swap(rich);
  return playback;
}

// Historical diagnostics accept borrowed rich preparation. Their construction
// remains off-thread; production banks use the consuming freeze above.
inline std::vector<QndPlaybackWave> copyQndWaves(std::span<const Sc88PreparedDryWave> rich) {
  std::vector<QndPlaybackWave> playback;
  playback.reserve(rich.size());
  for(const auto& wave:rich) {
    if(!wave.valid()) throw std::invalid_argument("Invalid diagnostic rich wave");
    QndPlaybackWave out;
    qndCopyWaveMetadata(out,wave); out.points=wave.points;
    playback.push_back(std::move(out));
  }
  return playback;
}

// A voice borrows immutable PCM and copies scalar metadata at note admission.
// Value storage also makes voice reset/copy safe: no pointer to its own fields.
struct QndPlaybackWaveView {
  std::span<const float> points;
  std::size_t loopStartPoint{};
  std::int64_t loopDeltaSum{};
  float predictorScale{};
  std::uint8_t rootKey{};
  Sc88SamplePlaybackMode playbackMode{Sc88SamplePlaybackMode::unknown};
  bool absolutePcm{};
  std::size_t qndVscEnd{},qndInitialPoint{};
  bool verified{};
  QndPlaybackWaveView() = default;
  template<class Wave> explicit QndPlaybackWaveView(const Wave& wave) noexcept
    : points(wave.points),loopStartPoint(wave.loopStartPoint),loopDeltaSum(wave.loopDeltaSum),
      predictorScale(wave.predictorScale),rootKey(wave.rootKey),playbackMode(wave.playbackMode),
      absolutePcm(wave.absolutePcm),qndVscEnd(wave.qndVscEnd),qndInitialPoint(wave.qndInitialPoint),
      verified(wave.valid()) {}
  bool valid() const noexcept {return verified;}
};
inline std::vector<QndPlaybackWaveView> borrowQndWaveViews(std::span<const Sc88PreparedDryWave> rich) {
  std::vector<QndPlaybackWaveView> views;
  views.reserve(rich.size());
  for(const auto& wave:rich)views.emplace_back(wave);
  return views;
}
