#pragma once
#include <cstdint>
#include "BloodImpacts.h"
namespace ovl {
// Opt-in, read-only research probe for Fallout 4 body blood decals.
// It never creates, moves, removes or persists decals: it only counts decal
// nodes present on the player's 3D and timestamps the engine's own screen
// splatter updates, so we can learn when blood is attached and how long the
// engine keeps it. No CPU readback of pixels, no save data, no render change.
class BloodProbeTracker {
public:
    // Pure logic so the lifetime semantics are unit-testable without the game.
    void ObserveSplatter(double now) noexcept {
        ++_events;
        if(_lastEvent<0)_firstEvent=now;
        _lastEvent=now;
    }
    void ObserveDecalCount(unsigned count,double now) noexcept {
        if(_seen && count==_last)return;
        if(_seen && _last>0 && _sinceChange>=0) {
            const double held=now-_sinceChange;
            if(held>_longestHeld)_longestHeld=held;
        }
        _sinceChange=now;_last=count;_seen=true;
        if(count>_peak)_peak=count;
    }
    struct Snapshot {
        unsigned decalNodes{},peakDecalNodes{};
        std::uint64_t splatterUpdates{};
        double sinceDecalChange{-1},splatterAge{-1},longestHeld{-1},splatterSpan{-1};
    };
    Snapshot Get(double now) const noexcept {
        Snapshot s;s.decalNodes=_last;s.peakDecalNodes=_peak;s.splatterUpdates=_events;
        if(_seen && _sinceChange>=0)s.sinceDecalChange=now-_sinceChange;
        if(_lastEvent>=0)s.splatterAge=now-_lastEvent;
        s.longestHeld=_longestHeld;
        if(_firstEvent>=0 && _lastEvent>=_firstEvent)s.splatterSpan=_lastEvent-_firstEvent;
        return s;
    }
    unsigned DecalNodes() const noexcept {return _last;}
private:
    unsigned _count{},_last{},_peak{};
    bool _seen{};
    double _sinceChange{-1},_firstEvent{-1},_lastEvent{-1},_longestHeld{-1};
    std::uint64_t _events{};
};
BloodProbeTracker& GetBloodProbe() noexcept;
// Latest engine-derived blood level, 0..1. Written on the game thread by the
// probe, read per frame by the renderer. A one-frame stale value is harmless for
// a slow cosmetic fade, so it is a relaxed atomic rather than a shared lock.
float BloodLevel() noexcept;
// Called/read under Renderer::_mutex. Event callbacks only publish scalar tickets.
std::array<BloodImpact,2> BloodMarks() noexcept;
bool InstallBloodHitListener();
void SetBloodHitSession(bool active) noexcept;
void ResetBloodLevel() noexcept;
// Called by the renderer when a definition actually uses an engine-driven blood
// layer, so the level is maintained without shipping the diagnostic probe on.
void RequestBloodTracking(bool needed) noexcept;
// Folds the newest observations into the level; inline so host tests need no game build.
// Pure so the fade semantics are host-testable without the game. The engine
// keeps body decals for about 30s, so the level decays at that rate rather than
// inventing its own timer.
inline float UpdateBloodLevel(float level,double dt,unsigned splatterUpdates,unsigned weaponBlood,unsigned geometry,bool cleared) noexcept {
    if(cleared)return 0.0f;
    float value=level;
    if(dt>0.0)value = value - static_cast<float>(dt)/30.0f;
    if(value<0.0f)value=0.0f;
    // The engine's splatter update hook fires on a timer, with and without
    // blood, so it must not add anything: a per-scan nudge outpaces the 30 s
    // decay and pins the level at full, which is why the visor never cleared.
    // Fresh weapon/body decals remain the decisive evidence.
    (void)splatterUpdates;
    value+=0.35f*static_cast<float>(weaponBlood)+0.25f*static_cast<float>(geometry);
    return value>1.0f?1.0f:value;
}

// Scans the player's 3D once per second while the probe is enabled.
void TickBloodProbe();
void ResetBloodProbe();
}
