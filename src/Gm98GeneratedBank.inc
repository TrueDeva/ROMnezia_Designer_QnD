// Included inside the build-local GM98 adapter, after the native parser.
std::unique_ptr<PreparedModel> prepareGeneratedGm98(
    const BackendDescriptor& descriptor, std::span<const std::byte> controls,
    std::span<const qnd::gm98::GeneratedWave> waves,
    std::span<const qnd::gm98::GeneratedPatch> patches)
{
    auto controlBank = parseDls(controls, true);
    DlsBank bank;
    bank.waves.reserve(waves.size());
    for (const auto& wave : waves) {
        DlsWave decoded;
        decoded.points.assign(wave.samples.begin(), wave.samples.end());
        decoded.sampleRate = wave.sampleRate;
        bank.waves.push_back(std::move(decoded));
    }
    if (patches.size() != controlBank.instruments.size())
        throw std::runtime_error("Generated GM98 patch count differs from the prepared controls.");

    for (const auto& patch : patches) {
        const auto address = std::tuple{patch.percussion, patch.bankMsb, patch.bankLsb, patch.program};
        const auto coordinate = [](const DlsInstrument& instrument) {
            return std::tuple{instrument.percussion, int(instrument.bankMsb),
                int(instrument.bankLsb), int(instrument.program)};
        };
        auto match = std::lower_bound(controlBank.instruments.begin(), controlBank.instruments.end(),
            address, [&coordinate](const auto& instrument, const auto& value) {
                return coordinate(instrument) < value;
            });
        if (match == controlBank.instruments.end() || coordinate(*match) != address
            || match->regions.size() != patch.zones.size())
            throw std::runtime_error("Generated GM98 zones do not match the prepared patch controls.");

        for (size_t index = 0; index < patch.zones.size(); ++index) {
            const auto& zone = patch.zones[index];
            auto& region = match->regions[index];
            auto parameters = region.parameters.value_or(controlBank.waves.at(region.waveIndex).parameters);
            parameters.unityNote = uint16_t(zone.rootKey);
            parameters.fineTune = int16_t(zone.tuneCents);
            parameters.hasLoop = zone.loopEnd != 0;
            parameters.loopStart = uint32_t(zone.loopStart);
            parameters.loopLength = uint32_t(zone.loopEnd - zone.loopStart);
            region.keyLow = uint8_t(zone.keyLow);
            region.keyHigh = uint8_t(zone.keyHigh);
            region.velocityLow = uint8_t(zone.velocityLow);
            region.velocityHigh = uint8_t(zone.velocityHigh);
            region.waveIndex = uint32_t(zone.asset);
            region.parameters = parameters;
        }
        // Moving regions consumes this address. Duplicate target addresses then fail.
        bank.instruments.push_back(std::move(*match));
    }
    std::ranges::sort(bank.instruments, [](const auto& left, const auto& right) {
        return std::tuple{left.percussion, left.bankMsb, left.bankLsb, left.program} <
               std::tuple{right.percussion, right.bankMsb, right.bankLsb, right.program};
    });
    return std::make_unique<Gm98PreparedModel>(descriptor, std::move(bank), std::vector<RomFingerprint>{});
}
