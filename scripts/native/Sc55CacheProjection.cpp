#include "LegacyBackends.h"
#include "GeneratedLibrary.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
double audition(qnd::LayerEngine& engine, int key, const qnd::PatchShape& shape = {}) {
    engine.reset();
    engine.setPatchShape(shape);
    std::array<float, 256> left{}, right{};
    gehenna::adel::RenderEvent note{};
    note.type = gehenna::adel::EventType::midi1;
    note.midiSize = 3;
    note.midi[0] = 0x90;
    note.midi[1] = uint8_t(key);
    note.midi[2] = 100;
    double energy = 0;
    for (int block = 0; block < 80; ++block) {
        if (block == 40) note.midi[0] = 0x80;
        const auto events = block == 0 || block == 40
            ? std::span<const gehenna::adel::RenderEvent>(&note, 1)
            : std::span<const gehenna::adel::RenderEvent>{};
        engine.render(left, right, events);
        for (size_t i = 0; i < left.size(); ++i) {
            if (!std::isfinite(left[i]) || !std::isfinite(right[i]))
                throw std::runtime_error("Generated playback produced a non-finite sample");
            energy += double(left[i]) * left[i] + double(right[i]) * right[i];
        }
    }
    return energy;
}

void verifyPlayback(const std::filesystem::path& controls, const qnd::GeneratedLibrary& library) {
    for (const auto* wave : {"wave-a.rom", "wave-b.rom", "wave-c.rom"})
        if (std::filesystem::exists(controls / wave))
            throw std::runtime_error("The playback witness must use a control-only source directory");
    qnd::LegacyBanks shapes(controls, library);
    qnd::BackendLibrary catalog(std::filesystem::path{});
    const std::pair<const char*, int> cases[] {
        {"roland.sc55.native-map.msb000.pc001", 60},
        {"roland.sc55.native-map.msb000.pc040", 98},
        {"roland.sc55.native-map.drums.pc001", 38},
    };
    for (const auto& [id, key] : cases) {
        const auto p = std::ranges::find(catalog.patches(), id, &qnd::Patch::id);
        const auto cached = std::ranges::find(library.patches, id, &qnd::GeneratedLibrary::Patch::id);
        if (p == catalog.patches().end() || cached == library.patches.end())
            throw std::runtime_error("Missing exact SC-55 playback witness");
        auto engine = shapes.create(*p, 48000., 256);
        if (!engine) throw std::runtime_error("Generated SC-55 engine could not open the patch");
        const double energy = audition(*engine, key);
        if (energy <= 1.e-10) throw std::runtime_error("Generated SC-55 engine rendered silence");
        if (key == 60) {
            qnd::PatchShape edited;
            edited.values[0] = .8f;
            const double shaped = audition(*engine, key, edited);
            if (std::abs(shaped - energy) <= energy * 1.e-6)
                throw std::runtime_error("Generated SC-55 playback lost the existing TVA attack");
        }
        std::cout << id << " key " << key << " energy " << std::setprecision(12) << energy << '\n';
    }
    std::cout << "Verified generated SC-55 playback, pitch zones, drum routing and TVA through the existing renderer\n";
}
}

int run(int argc, const char* const* argv) {
    try {
        const std::string_view mode = argc > 1 ? argv[1] : "";
        if (argc == 2 && mode == "--setup-capabilities") {
            std::cout << "{\"sc55\":true,\"mt32\":true,\"mt32Full\":true,\"canvas\":true,\"virtual\":true,"
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
                         "\"canvasFull\":\"windows-x64\","
                         "\"virtualFull\":\"windows-x64\","
#endif
                         "\"virtualDriverTables\":true,\"virtualDriverSystemTables\":true,\"mu10\":"
                      << (QND_SETUP_HAS_OBOE ? "true" : "false") << "}\n";
            return 0;
        }
        if (argc == 3 && mode == "--check-retained-virtual-library") {
            bool required = false;
#if defined(QND_VSC_OWNER_VOICE_TABLES)
            if (std::filesystem::u8path(argv[2]).is_absolute()) {
                const juce::File marker(juce::String::fromUTF8(argv[2]));
                const auto root = marker.loadFileAsString().trim();
                if (juce::File::isAbsolutePath(root)) {
                    const qnd::BackendLibrary library(std::filesystem::u8path(root.toStdString()));
                    required = library.generatedVirtualDriverTablesRequired();
                }
            }
#endif
            std::cout << "{\"virtualDriverTablesRequired\":" << (required ? "true" : "false") << "}\n";
            return 0;
        }
        if ((argc == 3 && (mode == "--verify-combined" || mode == "--verify-combined-oboe"))
            || (argc == 4 && mode == "--verify-setup-library")) {
            int expected = mode == "--verify-combined-oboe" ? 632 : 631;
            if (mode == "--verify-setup-library") {
                const std::string_view count = argv[3];
                const auto end = count.data() + count.size();
                const auto result = std::from_chars(count.data(), end, expected);
                constexpr int maximumGeneratedPatches = 5025 - 5 + qnd::laTonesFullPatchCount;
                if (result.ec != std::errc{} || result.ptr != end || expected < 235
                    || expected > maximumGeneratedPatches)
                    throw std::runtime_error("Invalid setup patch count");
            }
            qnd::BackendLibrary library(std::filesystem::u8path(argv[2]));
            if (!library.generatedMediaReady()
                || std::ranges::count_if(library.patches(), [](const auto& patch) { return patch.available; }) != expected)
                throw std::runtime_error(library.status());
            std::cout << "Verified the complete combined generated library\n";
            return 0;
        }
        if (argc == 3 && mode == "--verify-mu10") {
            qnd::verifyMu10Cache(std::filesystem::u8path(argv[2]));
            std::cout << "Verified the generated MU-10 Oboe library\n";
            return 0;
        }
        if ((argc == 3 || argc == 4) && mode == "--verify-la-tones-playback") {
            const int expected = argc == 4 && std::string_view(argv[3]) == "full" ? qnd::laTonesFullPatchCount : 5;
            if (argc == 4 && expected == 5)
                throw std::runtime_error("Expected 'full' for the complete LA Tones playback check.");
            qnd::BackendLibrary library(std::filesystem::u8path(argv[2]));
            if (!library.generatedMediaReady())
                throw std::runtime_error(library.status());
            const auto& patches = library.patches();
            int verified = 0;
            for (size_t index = 0; index < patches.size(); ++index) {
                const auto& patch = patches[index];
                if (!patch.available || !patch.id.starts_with("roland.mt32."))
                    continue;
                auto engine = library.createEngine(index, 48000., 256);
                if (!engine || audition(*engine, patch.object == qnd::PatchObject::drumKit ? 36 : 60) <= 1.e-10)
                    throw std::runtime_error("Generated LA Tones patch failed playback: " + patch.id);
                ++verified;
            }
            if (verified != expected)
                throw std::runtime_error("The LA Tones playback witness has the wrong patch count.");
            std::cout << "Verified " << verified << " LA Tones patches through the product renderer\n";
            return 0;
        }
        if ((argc == 3 && mode == "--verify") || (argc == 4 && mode == "--verify-playback")) {
            auto loaded = qnd::loadGeneratedLibrary(juce::File(juce::String::fromUTF8(argv[2])), {});
            if (!loaded.library) throw std::runtime_error(loaded.problem.toStdString());
            if (!std::ranges::all_of(loaded.library->patches, [](const auto& patch) {
                    return patch.id.starts_with("roland.sc55.");
                }) || !std::ranges::all_of(loaded.library->assets, [](const auto& asset) {
                    return asset.sampleRate == 32000. && asset.pcm.getNumChannels() == 1;
                }))
                throw std::runtime_error("Unexpected patch family or sample format");
            std::cout << "Verified " << loaded.library->assets.size() << " waves and "
                      << loaded.library->patches.size() << " exact SC-55 IDs through the QnD media loader\n";
            if (argc == 4) verifyPlayback(std::filesystem::u8path(argv[3]), *loaded.library);
            return 0;
        }
        const bool projectMu10 = argc == 3 && mode == "--project-mu10";
        const bool projectMt32Full = argc == 3 && mode == "--project-mt32-full";
        const bool projectMt32 = projectMt32Full || (argc == 3 && mode == "--project-mt32");
        const bool projectCanvas = argc == 5 && (mode == "--stream-owner-waves" || mode == "--canvas-control"
                                                || mode == "--project-canvas-full");
        const bool projectVirtualFull = argc == 6 &&
            (mode == "--stream-virtual-full-waves" || mode == "--virtual-full-controls");
        const bool projectVirtual = projectVirtualFull ||
            (argc == 6 && (mode == "--stream-virtual-waves" || mode == "--virtual-control"));
        if (argc != 2 && !projectMu10 && !projectMt32 && !projectCanvas && !projectVirtual)
            throw std::runtime_error("Expected a sound bank folder, an owner input set, or a verification command.");
#if defined(_WIN32)
        if ((projectVirtualFull || projectMt32Full) &&
            GetFileType(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stdout)))) != FILE_TYPE_PIPE)
            throw std::runtime_error("Read the full sound projection through a pipe.");
        if ((projectCanvas || projectVirtual) && _isatty(_fileno(stdout)) != 0)
            throw std::runtime_error("Read the sound projection through a pipe.");
        if (_setmode(_fileno(stdout), _O_BINARY) < 0)
            throw std::runtime_error("Could not open the binary projection stream");
#else
        struct stat outputStat {};
        if ((projectVirtualFull || projectMt32Full) && (fstat(STDOUT_FILENO, &outputStat) != 0 || !S_ISFIFO(outputStat.st_mode)))
            throw std::runtime_error("Read the full sound projection through a pipe.");
#endif
        if (projectMu10) {
            qnd::writeMu10CacheProjection(std::cout, std::filesystem::u8path(argv[2]));
        } else if (projectMt32) {
            qnd::writeMt32CacheProjection(std::cout, std::filesystem::u8path(argv[2]), projectMt32Full);
        } else if (projectCanvas && mode == "--project-canvas-full") {
            qnd::writeCanvasFullCacheProjection(std::cout, std::filesystem::u8path(argv[2]),
                std::filesystem::u8path(argv[3]), std::filesystem::u8path(argv[4]));
        } else if (projectCanvas) {
            qnd::writeCanvasCacheProjection(std::cout, std::filesystem::u8path(argv[2]),
                std::filesystem::u8path(argv[3]), std::filesystem::u8path(argv[4]), mode == "--canvas-control");
        } else if (projectVirtual) {
            qnd::writeVirtualCacheProjection(std::cout, {std::filesystem::u8path(argv[2]),
                std::filesystem::u8path(argv[3]), std::filesystem::u8path(argv[4]),
                std::filesystem::u8path(argv[5])}, mode == "--virtual-control" || mode == "--virtual-full-controls",
                projectVirtualFull);
        } else {
            // Construct the product catalogue without consulting the installed profile.
            qnd::BackendLibrary catalog(std::filesystem::path{});
            qnd::writeSc55CacheProjection(std::cout, std::filesystem::u8path(argv[1]), catalog.patches());
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    } catch (const std::string& error) {
        std::cerr << error << '\n';
    }
    return 1;
}

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> strings;
    strings.reserve(size_t(argc));
    for (int i = 0; i < argc; ++i) strings.push_back(juce::String(argv[i]).toStdString());
    std::vector<const char*> utf8;
    utf8.reserve(strings.size());
    for (const auto& arg : strings) utf8.push_back(arg.c_str());
    return run(argc, utf8.data());
}
#else
int main(int argc, char** argv) { return run(argc, argv); }
#endif
