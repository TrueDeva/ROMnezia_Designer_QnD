// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "CanvasEffects.h"
#ifndef QND_ENABLE_MOODX_PSX
#define QND_ENABLE_MOODX_PSX 1
#endif
#if QND_ENABLE_MOODX_PSX
#include "PsxReverb.h"
#endif
#include "LushReverb.h"
#include "DmsynthReverb.h"

namespace qnd {
inline constexpr int psxFirstType=14, psxLastType=22;

// Saved identities remain valid even in a build that omits the Console core.
inline constexpr bool masterEffectAvailable(int type) noexcept {
    return QND_ENABLE_MOODX_PSX || type < psxFirstType || type > psxLastType;
}

// One return and one transition shared by all families: a Canvas -> PSX
// switch never cascades the incoming network through the outgoing wet path.
class DesignerCore {
public:
    void prepare(double rate) {
        canvas_.prepare(rate);
#if QND_ENABLE_MOODX_PSX
        psx_.setSampleRate(rate);psx_.setDepth(1);
#endif
        lush_.prepare(rate);dmsynth_.prepare(rate);reset();
    }
    void select(int type) noexcept {
        type_=type;
        if(type==dmsynthWin98Type)dmsynth_.select(type);
        else if(type>=lushFirstType)lush_.select(type);
        else if(type<psxFirstType)canvas_.select(type);
#if QND_ENABLE_MOODX_PSX
        else {
            psx_.setMode(static_cast<psx::ReverbMode>(type-psxFirstType+1));
            psx_.reset();
        }
#endif
    }
    void reset() noexcept {
        canvas_.reset();
#if QND_ENABLE_MOODX_PSX
        psx_.reset();
#endif
        lush_.reset();dmsynth_.reset();
    }
    std::array<float,2> process(float left,float right) noexcept {
        if(type_==dmsynthWin98Type)return dmsynth_.process(left,right);
        if(type_<psxFirstType)return canvas_.process(left,right);
        if(type_>=lushFirstType)return lush_.process(left,right);
#if QND_ENABLE_MOODX_PSX
        const auto wet=psx_.process(left,right);return {wet.left,wet.right};
#else
        return {};
#endif
    }
    std::size_t preparedBytes() const noexcept {
        auto bytes=canvas_.preparedBytes()+lush_.preparedBytes()+dmsynth_.preparedBytes();
#if QND_ENABLE_MOODX_PSX
        // Largest PSX work area is 49,184 samples, with float data + epochs.
        bytes+=49184*(sizeof(float)+sizeof(std::uint64_t));
#endif
        return bytes;
    }
private:
    CanvasCore canvas_;
#if QND_ENABLE_MOODX_PSX
    psx::PsxReverb psx_;
#endif
    LushCore lush_;
    DmsynthCore dmsynth_;
    int type_{canvasFirstType};
};
using DesignerEffects = ReturnEffects<DesignerCore, canvasFirstType, dmsynthWin98Type, masterEffectAvailable>;
}
