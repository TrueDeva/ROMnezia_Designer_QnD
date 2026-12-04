// Included by the adapted SC-88 backend, in its namespace.
namespace {
static_assert(std::string_view{canvas_detail::mapSha256} == canvasControlSourceSha256);
constexpr auto canvasMissing = sc88DryAlphaMissingWave;

template<class Wave>
void validateCanvasGeometry(const Wave& wave, size_t frames, const canvas_detail::Wave& spec) {
    const bool looped = spec.mode == Sc88SamplePlaybackMode::forwardLoop ||
                        spec.mode == Sc88SamplePlaybackMode::pingPongLoop;
    if (frames != spec.frames || wave.rootKey != spec.rootKey || wave.qndInitialPoint != spec.initialPoint
        || wave.playbackMode != spec.mode || wave.absolutePcm || wave.qndVscEnd != 0U
        || wave.loopDeltaSum != 0 || wave.predictorScale != 1.0f / float(spec.divisor)
        || (looped && wave.loopStartPoint != spec.loopStart))
        throw std::invalid_argument("A Studio Bank or 88 Series wave differs from its verified geometry.");
}

auto canvasAddress(const Sc88DryAlphaPatch& patch) noexcept {
    return std::tuple(patch.toneMap, patch.bankMsb, patch.program);
}

auto findCanvasPatches(std::span<const Sc88DryAlphaPatch> source) {
    std::vector<Sc88DryAlphaPatch> output;
    output.reserve(canvas_detail::patches.size());
    for (const auto& spec : canvas_detail::patches) {
        const auto address = std::tuple(spec.map, spec.bank, spec.program);
        const auto patch = std::lower_bound(source.begin(), source.end(), address,
              [](const auto& candidate, auto value) { return canvasAddress(candidate) < value; });
        if (patch == source.end() || canvasAddress(*patch) != address || patch->partialCount != spec.partialCount)
            throw std::invalid_argument("A verified Studio Bank or 88 Series address is missing.");
        output.push_back(*patch);
    }
    return output;
}

auto canvasWaveOrder(std::span<const Sc88DryAlphaPatch> patches, size_t sourceWaveCount) {
    std::array<std::uint16_t, canvas_detail::waves.size()> order;
    order.fill(canvasMissing);
    std::vector<std::uint16_t> inverse(sourceWaveCount, canvasMissing);
    for (size_t index = 0; index < patches.size(); ++index) {
        const auto& patch = patches[index];
        for (const auto& range : canvas_detail::patches[index].ranges) {
            const auto& partial = patch.partials[range.partial];
            for (auto key = range.first; key <= range.last; ++key) {
                const auto source = partial.notes[key].waveIndex;
                if (source >= sourceWaveCount ||
                    (order[range.wave] != canvasMissing && order[range.wave] != source) ||
                    (inverse[source] != canvasMissing && inverse[source] != range.wave))
                    throw std::invalid_argument("A Studio Bank or 88 Series note route differs from the verified map.");
                order[range.wave] = source;
                inverse[source] = static_cast<std::uint16_t>(range.wave);
            }
        }
    }
    if (std::ranges::find(order, canvasMissing) != order.end())
        throw std::invalid_argument("The Studio Bank and 88 Series waveform map is incomplete.");
    return order;
}

void writeCanvasU32(std::ostream& output, std::uint32_t value) {
    const std::array bytes{
        static_cast<char>(value), static_cast<char>(value >> 8),
        static_cast<char>(value >> 16), static_cast<char>(value >> 24)
    };
    output.write(bytes.data(), bytes.size());
}

void writeCanvasWaves(std::ostream& output, std::span<const QndPlaybackWave> waves,
                      std::span<const std::uint16_t> order) {
    static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);
    output.write("QNDCANV1", 8);
    writeCanvasU32(output, static_cast<std::uint32_t>(order.size()));
    for (size_t index = 0; index < order.size(); ++index) {
        const auto& spec = canvas_detail::waves[index];
        const auto& source = waves[order[index]];
        writeCanvasU32(output, static_cast<std::uint32_t>(spec.id.size()));
        output.write(spec.id.data(), spec.id.size());
        writeCanvasU32(output, spec.frames);
        writeCanvasU32(output, spec.divisor);
        const auto bytes = std::as_bytes(std::span(source.points));
        output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
}

std::vector<RomFingerprint> canvasControlSources() {
    return {
        {"88 Series control", RomRole::control, 524288U, controlHash, EvidenceClass::nativeDevice},
        {"88 Series canonical wave", RomRole::wave, 8388608U, waveHash, EvidenceClass::reconstructed},
        {"Studio Bank reference", RomRole::unknown, 27347456U, sccoreHash, EvidenceClass::softwareReference}
    };
}
}

std::span<const std::string_view> generatedCanvasPatchIds() noexcept { return canvas_detail::ids; }

std::string_view generatedCanvasMapSha256() noexcept { return canvas_detail::mapSha256; }

void writeCanvasProjection(std::ostream& output, const PreparedModel& model, CanvasProjectionPart part) {
    const auto* full = dynamic_cast<const Sc88Model*>(&model);
    if (full == nullptr)
        throw std::invalid_argument("Expected the prepared Studio Bank and 88 Series model.");
    auto selected = findCanvasPatches(full->patches());
    const auto waves = full->waves();
    const auto order = canvasWaveOrder(selected, waves.size());
    for (size_t index = 0; index < order.size(); ++index) {
        const auto& source = waves[order[index]];
        validateCanvasGeometry(source, source.points.size(), canvas_detail::waves[index]);
    }

    if (part == CanvasProjectionPart::waves) {
        writeCanvasWaves(output, waves, order);
    } else {
        std::vector<QndPlaybackWave> compact;
        compact.reserve(order.size());
        for (auto index : order)
            compact.push_back(waves[index]);
        for (size_t index = 0; index < selected.size(); ++index) {
            auto& patch = selected[index];
            for (const auto& range : canvas_detail::patches[index].ranges)
                for (auto key = range.first; key <= range.last; ++key)
                    patch.partials[range.partial].notes[key].waveIndex = static_cast<std::uint16_t>(range.wave);
        }
        std::ranges::sort(selected, {}, canvasAddress);
        const auto control = describeCanvasControls(full->interpolationKernel(), full->referenceTables(), selected, compact);
        const auto bytes = encodeCanvasControls(control);
        if (sha256(bytes).hex() != canvasControlPayloadSha256)
            throw std::runtime_error("Studio Bank and 88 Series controls differ from the verified preparation.");
        output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
    if (!output.flush())
        throw std::runtime_error("The Studio Bank and 88 Series projection did not complete.");
}

void writeFullCanvasProjection(std::ostream& output, const PreparedModel& model,
    std::span<const std::byte> studio, std::span<const qnd::canvas::FullCatalogueSelector> catalogue) {
    const auto* original = dynamic_cast<const Sc88Model*>(&model);
    if (original == nullptr)
        throw std::invalid_argument("Expected the prepared Studio Bank and 88 Series model.");
    const auto drums = freezeScvaDrums(prepareScvaDrums(studio));
    const qnd::canvas::FullProjection bank(original->patches(), original->waves(),
        original->interpolationKernel(), original->referenceTables(), drums, catalogue);
    const auto controls = encodeCanvasFullControls(bank.controls());

    const auto quote = [](std::string_view id) {
        if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != id.npos)
            throw std::invalid_argument("Invalid full Canvas projection identifier.");
        return "\"" + std::string(id) + "\"";
    };
    const auto assets = bank.assets();
    std::string metadata = "{\"schema\":1,\"canvasWaves\":[";
    for (std::size_t index = 0; index < assets.size(); ++index) {
        if (index) metadata += ',';
        metadata += "{\"id\":" + quote(assets[index].id)
                    + ",\"frames\":" + std::to_string(assets[index].points.size()) + "}";
    }
    metadata += "],\"patches\":[";
    bool first = true;
    for (const auto& id : bank.patchIds()) {
        if (!first) metadata += ',';
        first = false;
        metadata += "{\"id\":" + quote(id) + "}";
    }
    metadata += "]}\n";

    static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);
    output.write("QNDCFP2W", 8);
    writeCanvasU32(output, static_cast<std::uint32_t>(metadata.size()));
    writeCanvasU32(output, static_cast<std::uint32_t>(controls.size()));
    writeCanvasU32(output, static_cast<std::uint32_t>(assets.size()));
    output.write(metadata.data(), static_cast<std::streamsize>(metadata.size()));
    output.write(reinterpret_cast<const char*>(controls.data()), static_cast<std::streamsize>(controls.size()));
    for (const auto& asset : assets) {
        writeCanvasU32(output, static_cast<std::uint32_t>(asset.points.size()));
        const auto pcm = std::as_bytes(asset.points);
        output.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(pcm.size()));
    }
    if (!output.flush())
        throw std::runtime_error("The full Canvas projection did not complete.");
}

std::unique_ptr<PreparedModel> prepareGeneratedCanvas(const BackendDescriptor& descriptor,
    std::span<const std::byte> bytes, std::span<const std::span<const float>> pcm) {
    auto controls = decodeCanvasControls(bytes);
    if (controls.waves.size() != canvas_detail::waves.size() || pcm.size() != controls.waves.size()
        || controls.patches.size() != canvas_detail::patches.size() ||
        !std::ranges::is_sorted(controls.patches, {}, canvasAddress))
        throw std::invalid_argument("Unexpected Studio Bank and 88 Series control map.");
    const auto selected = findCanvasPatches(controls.patches);
    const auto order = canvasWaveOrder(selected, controls.waves.size());

    std::vector<QndPlaybackWave> waves;
    waves.reserve(pcm.size());
    for (size_t index = 0; index < pcm.size(); ++index) {
        if (order[index] != index)
            throw std::invalid_argument("The Studio Bank and 88 Series control and sample order differ.");
        const auto& meta = controls.waves[index];
        const auto& points = pcm[index];
        validateCanvasGeometry(meta, meta.frames, canvas_detail::waves[index]);
        if (points.size() != meta.frames ||
            !std::ranges::all_of(points, [](float point) { return std::isfinite(point); }))
            throw std::invalid_argument("A generated Studio Bank or 88 Series wave has invalid samples.");
        const bool looped = meta.playbackMode == Sc88SamplePlaybackMode::forwardLoop ||
                            meta.playbackMode == Sc88SamplePlaybackMode::pingPongLoop;
        if (looped && meta.loopStartPoint != 0U && points[meta.loopStartPoint - 1U] != points.back())
            throw std::invalid_argument("A generated Studio Bank or 88 Series loop does not close.");
        QndPlaybackWave wave;
        wave.points.assign(points.begin(), points.end());
        wave.loopStartPoint = meta.loopStartPoint;
        wave.loopDeltaSum = meta.loopDeltaSum;
        wave.predictorScale = meta.predictorScale;
        wave.rootKey = meta.rootKey;
        wave.playbackMode = meta.playbackMode;
        wave.absolutePcm = meta.absolutePcm;
        wave.qndVscEnd = meta.qndVscEnd;
        wave.qndInitialPoint = meta.qndInitialPoint;
        waves.push_back(std::move(wave));
    }
    return std::make_unique<Sc88Model>(descriptor, canvasControlSources(), std::move(controls.interpolation),
        std::move(controls.tables), std::move(waves), std::move(controls.patches));
}

