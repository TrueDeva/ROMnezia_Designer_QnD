// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace qnd::mitfx::detail {
// Independently authored arithmetic model of the qualified neutral/chromatic
// observations. No vendor instructions, tables or runtime are included.
struct PitchFixClock {
    std::size_t threshold{288},counter{};
    int elapsedMs{6};
    void prepare(double rate) noexcept {
        threshold=std::size_t(6.f*float(rate)/1000.f);
        elapsedMs=std::max(1,int(float(threshold+1)*(1000.f/float(rate))));
        counter=0;
    }
    void reset() noexcept {counter=0;}
    bool advance() noexcept {
        const bool due=counter>threshold;
        if(due)counter=0;
        ++counter;
        return due;
    }
};

struct PitchFixController {
    std::int32_t stage1{},stage2{},previous{},derivative{},accumulator{};
    std::int32_t target{},quantizedInput{},correction{},current{},desired{};
    bool acquired{},adaptive{};
    float speed{100},tolerance{50},rate{},coefficient{};
    int lostMs{};

    static std::int32_t signedBits(std::uint32_t x) noexcept {
        return std::int32_t(x<=0x7fffffffu?std::int64_t(x):std::int64_t(x)-0x100000000ll);
    }
    static std::int32_t add(std::int32_t a,std::int32_t b) noexcept {
        return signedBits(std::uint32_t(a)+std::uint32_t(b));
    }
    static std::int32_t filter(std::int32_t x,std::int32_t y,std::uint32_t k) noexcept {
        const auto product=signedBits((std::uint32_t(x)-std::uint32_t(y))*k);
        const std::int64_t wide=product;
        const auto delta=wide>=0?wide/65536:-((-wide+65535)/65536);
        return add(y,std::int32_t(delta));
    }
    static std::uint32_t weight(float a,int elapsed) noexcept {
        const float residual=1.f-a;float power=residual;
        for(int i=1;i<elapsed;++i)power=power*residual;
        return std::uint32_t((1.-double(power))*65536.);
    }
    void configure(float s,float t) noexcept {
        if(t!=tolerance)acquired=false;
        speed=s;tolerance=t;
        const float normalized=t/100.f;
        coefficient=t==100.f?0.f:float(std::pow(2.,double(float(float(normalized*normalized)*-9.f))));
        if(s<=0.f)rate=0.f;
        else if(s!=100.f) {
            const float power=float(double(float(s*.25f-1.f))*.425);
            rate=float(std::pow(2.,double(power)))/10.f;
        }
    }
    void reset() noexcept {
        stage1=stage2=previous=derivative=accumulator=0;
        target=quantizedInput=correction=current=desired=0;
        acquired=adaptive=false;lostMs=0;
    }
    void slew(std::int32_t requested,int elapsed) noexcept {
        desired=requested;
        if(speed==100.f){correction=desired;return;}
        if(desired==0){current=correction=0;return;}
        const auto movement=std::max(1,int(float(float(elapsed)*rate)));
        if(current>desired)current=std::max(desired,current-movement);
        else if(current<desired)current=std::min(desired,current+movement);
        correction=current;
    }
    void process(std::int32_t candidate,bool valid,int elapsed) noexcept {
        if(!valid) {
            acquired=false;lostMs=std::min(1000,lostMs+elapsed);
            if(lostMs>=100) {
                desired=0;
                current+=std::clamp(-current,-elapsed,elapsed);correction=current;
            }
            return;
        }
        lostMs=0;
        candidate=std::clamp(candidate,0,12700);
        if(!acquired) {
            stage1=stage2=candidate;
            derivative=(candidate-previous)*100;
            adaptive=false;acquired=true;
        }
        float a=coefficient;
        if(adaptive)a=std::max(a,float(std::min(1000,2*std::abs(candidate-stage1)+25))/1000.f);
        const auto k=weight(a,elapsed);
        derivative=filter((candidate-previous)*100,derivative,weight(.15f,elapsed));
        previous=candidate;
        stage1=filter(candidate,stage1,k);stage2=filter(stage1,stage2,k);
        const auto residual=candidate-stage2;
        if((residual<0&&accumulator>0)||(residual>0&&accumulator<0))accumulator=0;
        if(std::abs(residual)>80)accumulator=add(accumulator,residual+(residual>0?80:-80));
        const auto movement=std::abs(std::int64_t(derivative));
        if(movement<80&&accumulator!=0)accumulator=add(accumulator,(accumulator>0?1:-1)*int(3200-30*movement));
        adaptive=std::abs(std::int64_t(accumulator))>40000;
        if(std::abs(stage2-target)>=50&&std::abs(stage2-quantizedInput)>=25) {
            target=std::clamp(((stage2+50)/100)*100,0,12700);
            quantizedInput=stage2;
        }
        slew(target-candidate,elapsed);
    }
};
}
