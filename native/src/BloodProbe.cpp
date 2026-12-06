#include "BloodProbe.h"
#include "BloodImpacts.h"
#include "Settings.h"
#include <atomic>
#include <chrono>

namespace ovl {
namespace {
BloodHitInbox inbox{BloodHashSeed(static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()))};
BloodImpactPool impacts; // render-owned, tick/read only inside Renderer::_mutex
BloodProbeTracker tracker; // retained pure historical diagnostic API
std::atomic<float> level{};
std::atomic<bool> wanted{};
std::atomic<unsigned> callbacks{},inactive{},unwanted{},otherTarget{},observed{},qualified{},noData{},nonPhysical{},lastTarget{},healthHits{};
std::atomic<float> lastHealth{},lastPhysical{};
}
float BloodLevel() noexcept {return level.load(std::memory_order_relaxed);}
std::array<BloodImpact,2> BloodMarks() noexcept {return impacts.Marks();}
void RequestBloodTracking(bool needed) noexcept {wanted.store(needed,std::memory_order_relaxed);}
void SetBloodHitSession(bool active) noexcept {inbox.Session(active);level.store(0,std::memory_order_relaxed);}
void ResetBloodLevel() noexcept {inbox.Session((inbox.Snapshot()&BloodHitInbox::kActive)!=0);level.store(0,std::memory_order_relaxed);}
BloodProbeTracker& GetBloodProbe() noexcept {return tracker;}
void ResetBloodProbe() {ResetBloodLevel();}
}

#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
#include "RE/Fallout.h"
#include "RE/T/TESHitEvent.h"
#include "REX/LOG.h"
namespace ovl {
namespace {
class HitListener final:public RE::BSTEventSink<RE::TESHitEvent> {
    RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent& event,RE::BSTEventSource<RE::TESHitEvent>*) override {
        // NiPointer target is owned by the dispatched event. Copy only scalar
        // fields while the callback is valid; never retain an engine pointer.
        callbacks.fetch_add(1,std::memory_order_relaxed);
        const auto ticket=inbox.Snapshot();
        if(!(ticket&BloodHitInbox::kActive)){inactive.fetch_add(1,std::memory_order_relaxed);return RE::BSEventNotifyControl::kContinue;}
        if(!wanted.load(std::memory_order_relaxed)){unwanted.fetch_add(1,std::memory_order_relaxed);return RE::BSEventNotifyControl::kContinue;}
        const auto target=event.target?event.target->formID:0;lastTarget.store(target,std::memory_order_relaxed);
        if(target!=0x14){otherTarget.fetch_add(1,std::memory_order_relaxed);return RE::BSEventNotifyControl::kContinue;}
        observed.fetch_add(1,std::memory_order_relaxed);
        if(!event.usesHitData){noData.fetch_add(1,std::memory_order_relaxed);return RE::BSEventNotifyControl::kContinue;}
        const auto health=event.hitData.healthDamage,physical=event.hitData.physicalDamage;
        lastHealth.store(health,std::memory_order_relaxed);lastPhysical.store(physical,std::memory_order_relaxed);
        if(QualifiesBloodHit(event.target->formID,true,health,physical,event.hitData.flags.underlying())) {
            if(inbox.Publish(ticket))qualified.fetch_add(1,std::memory_order_relaxed);
        } else nonPhysical.fetch_add(1,std::memory_order_relaxed);
        return RE::BSEventNotifyControl::kContinue;
    }
};
HitListener listener;
std::atomic<bool> installed{};
}
bool InstallBloodHitListener() {
    // Idempotent RegisterSink is rechecked at load/new-game boundaries. Do not
    // assume a registration made at GameDataReady survives source lifecycle.
    auto* source=RE::TESHitEvent::GetEventSource();
    if(!source){REX::WARN("blood hits: event source unavailable; physical-hit blood disabled (no unsafe scan fallback)");return false;}
    source->RegisterSink(&listener);installed.store(true,std::memory_order_release);
    REX::INFO("blood hits: player TESHitEvent listener registered/rechecked; global effect scans and ScreenSplatter hooks removed");
    return true;
}
void TickBloodProbe() {
    using Clock=std::chrono::steady_clock;
    static auto previous=Clock::now();static double nextLog{};
    const auto now=Clock::now();const double dt=std::chrono::duration<double>(now-previous).count();previous=now;
    // Player health is authoritative engine state. TESHitEvent never reported the
    // player as its target in live logs (all events had another target), so damage
    // is also folded in here: any real decrease stamps one impact. Threshold
    // avoids float noise and tiny regen jitter counting as a hit.
    if(auto* player=RE::PlayerCharacter::GetSingleton()) {
        auto* info=RE::ActorValue::GetSingleton()?RE::ActorValue::GetSingleton()->health:nullptr;
        const float health=info?player->GetActorValue(*info):-1.f;
        static float previousHealth{-1};
        if(previousHealth>=0 && health<previousHealth-.5f) {
            const auto ticket=inbox.Snapshot();
            if((ticket&BloodHitInbox::kActive) && inbox.Publish(ticket))healthHits.fetch_add(1,std::memory_order_relaxed);
        }
        if(health>0)previousHealth=health;else previousHealth=-1;
    }
    const auto state=inbox.Snapshot();impacts.Tick(state,dt);
    level.store(impacts.Level(),std::memory_order_relaxed);
    const double seconds=std::chrono::duration<double>(now.time_since_epoch()).count();
    if(seconds>=nextLog && (wanted.load(std::memory_order_relaxed)||GetRuntimeSettings().bloodProbe)) {
        nextLog=seconds+5;unsigned count=0;for(const auto& mark:impacts.Marks())if(mark.active)++count;
        REX::INFO("blood delivery: callbacks={} inactive={} unwanted={} otherTarget={} lastTarget={:X} sessionActive={} wanted={}",
            callbacks.load(),inactive.load(),unwanted.load(),otherTarget.load(),lastTarget.load(),(state&BloodHitInbox::kActive)!=0,wanted.load());
        REX::INFO("blood hits: listener={} playerEvents={} accepted={} noData={} filtered={} health={:.3f} physical={:.3f} marks={} sequence={} level={:.3f} healthHits={}",
            installed.load(),observed.load(),qualified.load(),noData.load(),nonPhysical.load(),lastHealth.load(),lastPhysical.load(),count,static_cast<unsigned>(state),impacts.Level(),healthHits.load());
    }
}
}
#else
namespace ovl {bool InstallBloodHitListener(){return false;}void TickBloodProbe(){impacts.Tick(inbox.Snapshot(),0);}}
#endif
