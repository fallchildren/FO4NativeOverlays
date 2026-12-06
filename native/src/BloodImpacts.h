#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace ovl {
// Scalar event data only. This is intentionally a physical-hit heuristic, not
// proof that the engine produced a native blood decal for that particular hit.
inline bool QualifiesBloodHit(std::uint32_t target,bool hasData,float health,float physical,std::uint32_t flags) noexcept {
    constexpr std::uint32_t predicted=(1u<<13)|(1u<<14);
    return target==0x14 && hasData && std::isfinite(health) && std::isfinite(physical) &&
        health>0 && physical>0 && !(flags&predicted);
}
// Callback publication uses bounded lock-free scalar CAS; no render/game pointers,
// allocations or container traversal. A session transition invalidates in-flight
// CAS publications, so pre-load hits cannot arrive in the next save's inbox.
class BloodHitInbox {
public:
    explicit BloodHitInbox(std::uint32_t seed=0) noexcept:_state(std::uint64_t(seed&0x7fffffffu)<<32){}
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::uint64_t Snapshot() const noexcept {return _state.load(std::memory_order_acquire);}
    void Session(bool active) noexcept {
        auto old=Snapshot();
        for(;;) {
            auto epoch=((old>>32)+1)&0x7fffffffull;
            const auto next=(epoch<<32)|(active?kActive:0);
            if(_state.compare_exchange_weak(old,next,std::memory_order_acq_rel))return;
        }
    }
    bool Publish() noexcept {return Publish(Snapshot());}
    bool Publish(std::uint64_t ticket) noexcept {
        auto old=ticket;const auto epoch=ticket>>32;
        for(unsigned tries=0;tries<4&&(old&kActive)&&(old>>32)==epoch;++tries) {
            auto next=old+1;
            if(static_cast<std::uint32_t>(next)==0) next=((old+(1ull<<32))&~0xffffffffull)|1;
            if(_state.compare_exchange_weak(old,next,std::memory_order_acq_rel))return true;
        }
        return false;
    }
    static constexpr std::uint64_t kActive=1ull<<63;
private:
    std::atomic<std::uint64_t> _state{};
};
inline std::uint32_t BloodHashSeed(std::uint64_t value) noexcept {
    auto x=static_cast<std::uint32_t>(value^(value>>32));
    x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;
}
struct BloodImpact {
    std::uint64_t id{};
    float age{};
    std::uint32_t seed{};
    bool active{};
    float Level() const noexcept {return active?std::clamp(1-age/30.f,0.f,1.f):0.f;}
    template<class Quad> void Apply(Quad& q) const noexcept {
        const float aspect=std::max(q.transform[1],.1f);
        const auto random=[&](unsigned shift) {return float((seed>>shift)&255)/255.f;};
        // Marks are screen-space stamps, so place them in the same units as rect
        // and never as fractions of the quad: a layer may use a padded "cover" quad
        // far larger than the screen (observed -1.18,-3.15,2.36,6.30), where any
        // fraction puts the mark outside the visible aperture.
        const float height=2.f*(.16f+.06f*random(8)); // 16..22% of screen height
        const float width=height*(2.f/3.f)/aspect;    // atlas cell is 2:3
        // Keep the aiming centre clear: the inner edge of a mark stays at least a
        // third of the screen away from the middle, and no mark leaves the visible
        // area even at extreme aspect ratios.
        const float clear=.32f;
        const float low=clear+width*.5f,high=std::max(1.f-.02f-width*.5f,low);
        const float side=(seed&1)?low+(high-low)*random(16):-(low+(high-low)*random(16));
        const float riseLimit=std::max(1.f-.02f-height*.5f,0.f);
        const float rise=(seed&2)?riseLimit*random(24):-riseLimit*random(24);
        q.rect[0]=side-width*.5f;q.rect[1]=rise-height*.5f;
        q.rect[2]=width;q.rect[3]=height;
        // Four independent native shapes, in a 2x2 atlas of 256x384 cells.
        const unsigned tile=static_cast<unsigned>(id)%4;
        constexpr float ex=.5f/512,ey=.5f/768;
        q.uvScale[0]=.5f-2*ex;q.uvScale[1]=.5f-2*ey;
        q.uvOffset[0]=float(tile%2)*.5f+ex;q.uvOffset[1]=float(tile/2)*.5f+ey;
        if(seed&4){q.uvOffset[0]+=q.uvScale[0];q.uvScale[0]=-q.uvScale[0];}
        q.interiorAmbient[3]=2; // screen-space flow on atlas-stamped artwork
        q.timing[0]=age; // fluid starts with its impact, not application uptime
    }
};
class BloodImpactPool {
public:
    static constexpr unsigned kCapacity=2;
    void Tick(std::uint64_t snapshot,double dt) noexcept {
        const auto generation=snapshot>>32;
        if(generation!=_generation) {_marks={};_generation=generation;_serial=0;}
        for(auto& mark:_marks)if(mark.active) {
            mark.age+=static_cast<float>(std::clamp(dt,0.,60.));
            if(mark.age>=30)mark.active=false;
        }
        const auto serial=static_cast<std::uint32_t>(snapshot);
        if(!(snapshot&BloodHitInbox::kActive)) {_marks={};_serial=serial;return;}
        if(serial==_serial)return;
        // Bounded coalescing: retain the latest two impacts if rendering paused.
        const auto count=std::min<std::uint32_t>(serial-_serial,kCapacity);
        for(unsigned n=count;n>0;--n) {
            const auto id=(snapshot&~0xffffffffull)|(serial-n+1);
            auto* slot=&_marks[0];
            for(auto& mark:_marks)if(!mark.active){slot=&mark;break;}else if(mark.age>slot->age || (mark.age==slot->age && mark.id<slot->id))slot=&mark;
            auto seed=BloodHashSeed(id);
            for(const auto& kept:_marks)if(&kept!=slot&&kept.active&&((seed^kept.seed)&3)==0)seed^=1u;
            *slot={id,0,seed,true};
        }
        _serial=serial;
    }
    const std::array<BloodImpact,kCapacity>& Marks() const noexcept {return _marks;}
    float Level() const noexcept {float result=0;for(const auto& mark:_marks)result=std::max(result,mark.Level());return result;}
private:
    std::array<BloodImpact,kCapacity> _marks{};
    std::uint64_t _generation{};
    std::uint32_t _serial{};
};
}
