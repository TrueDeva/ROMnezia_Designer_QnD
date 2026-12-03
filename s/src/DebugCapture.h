#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace qnd {
// Single audio writer, arbitrary control-thread readers. Every payload word is
// atomic: a conventional seqlock around plain storage would be a C++ data race.
// Sequential consistency makes an overlapping overwrite detectable, including
// when the producer laps a reader. Readers never wait for the audio thread.
template<size_t Capacity, size_t Words> class DebugCaptureRing {
public:
    struct Entry { uint64_t sequence; std::array<uint64_t, Words> words; };
    struct Snapshot { uint64_t total = 0, skipped = 0; std::vector<Entry> entries; };
    void push(const std::array<uint64_t, Words>& words) noexcept {
        const auto sequence = ++written; auto& cell = cells[(sequence - 1) % Capacity];
        cell.stamp.store(0);
        for(size_t i = 0; i < Words; ++i) cell.words[i].store(words[i]);
        cell.stamp.store(sequence); published.store(sequence);
    }
    Snapshot snapshot() const {
        Snapshot out; out.total = published.load(); out.entries.reserve(Capacity);
        const auto first = out.total > Capacity ? out.total - Capacity + 1 : 1;
        for(auto sequence = first; sequence <= out.total; ++sequence) {
            const auto& cell = cells[(sequence - 1) % Capacity]; Entry entry {sequence, {}};
            const auto before = cell.stamp.load();
            for(size_t i = 0; i < Words; ++i) entry.words[i] = cell.words[i].load();
            if(before == sequence && cell.stamp.load() == sequence) out.entries.push_back(entry);
            else ++out.skipped;
        }
        return out;
    }
private:
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    struct Cell { std::atomic<uint64_t> stamp {0}; std::array<std::atomic<uint64_t>, Words> words {}; };
    std::array<Cell, Capacity> cells {};
    uint64_t written = 0; // Audio writer only, never reset by a control thread.
    std::atomic<uint64_t> published {0};
};
}
