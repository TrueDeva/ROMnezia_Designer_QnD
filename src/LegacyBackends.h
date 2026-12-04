#pragma once
#include "BackendLibrary.h"
#include <iosfwd>
namespace qnd {
struct GeneratedLibrary;
// Setup-only stream. Pass decoded waves directly to the fitter.
void writeSc55CacheProjection(std::ostream&, const std::filesystem::path&, std::span<const Patch>);
void writeMt32CacheProjection(std::ostream&, const std::filesystem::path&, bool complete = false);

// Exact SC-55 v1.21 / MT-32 old v1.07 owner media, prepared off the callback.
class LegacyBanks {
public:
    explicit LegacyBanks(const std::filesystem::path& folder);
    LegacyBanks(const std::filesystem::path& sc55ControlDirectory, const GeneratedLibrary&);
    LegacyBanks(const std::filesystem::path& sc55Directory, const GeneratedLibrary* sc55,
                const std::filesystem::path& mt32Directory, const GeneratedLibrary* mt32);
    ~LegacyBanks();
    bool supports(const Patch&) const;
    std::string status() const;
    std::unique_ptr<LayerEngine> create(const Patch&,double,std::uint32_t) const;
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
}
