#pragma once
// QnD-only adapter support, AGPL-3.0-only. Each EmuSC instance is owned by
// exactly one audio callback at a time. No global heap replacement is used.
#include <array>
#include "PatchControls.h"
#include <cstddef>
#include <cstdint>
#include <new>
#include <cassert>
namespace qndemu {
struct SingleThreadMutex { void lock() noexcept {} void unlock() noexcept {} };
struct Arena {
    static constexpr size_t capacity=1024, payloadSize=2048;
    struct alignas(64) Slot {
        Arena* owner{};
        size_t index{};
        alignas(64) std::byte data[payloadSize];
    };
    std::array<Slot,capacity> slots;
    std::array<size_t,capacity> free;
    size_t count=capacity, highWater=0;
    uint32_t random=0x55a123u;
    qnd::PatchShape shape{};
    int instrumentOverride=-1;
    int portaTarget=0, portaIndex=-1;
    std::array<int,28> portaBase{};
    Arena() {
        for(size_t i=0;i<capacity;++i) {slots[i].owner=this;slots[i].index=i;free[i]=i;}
    }
    void* acquire(size_t size) {
        // Admission is bounded to <=50 partials and 64 notes on one part;
        // all seven partial objects and both note objects fit in 1024 slots.
        if(size>payloadSize || count==0) throw std::bad_alloc();
        auto* result=slots[free[--count]].data;
        highWater=capacity-count>highWater ? capacity-count : highWater;
        return result;
    }
    static void release(void* p) noexcept {
        if(!p)return;
        auto* slot=reinterpret_cast<Slot*>(static_cast<std::byte*>(p)-offsetof(Slot,data));
        assert(slot->owner->count<capacity);
        slot->owner->free[slot->owner->count++]=slot->index;
    }
};
inline thread_local Arena* current=nullptr;
struct Scope {
    Arena* previous;
    explicit Scope(Arena& a) noexcept :previous(current) {current=&a;}
    ~Scope() {current=previous;}
};
inline unsigned random() noexcept {
    auto& x=current->random;x^=x<<13;x^=x>>17;x^=x<<5;return x&0x7fffffffu;
}
}
#define QND_EMUSC_POOL \
    static void* operator new(size_t n) {return qndemu::current->acquire(n);} \
    static void operator delete(void* p) noexcept {qndemu::Arena::release(p);}
