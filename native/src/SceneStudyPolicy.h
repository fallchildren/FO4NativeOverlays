#pragma once
namespace ovl {
// Developer-only, foreground screenshot key rising edge. No retrigger while
// busy, no held-key repeats, at most four captures per process lifetime.
struct SceneStudyPolicy {
    bool held{};
    unsigned captures{};
    unsigned long long nextAllowed{};
    bool Trigger(bool armed,bool foreground,bool down,bool busy,unsigned long long now) noexcept {
        const bool edge=down&&!held;held=down;
        return edge&&foreground&&Accept(armed,busy,now);
    }
    bool Ready(bool armed,bool busy,unsigned long long now) const noexcept {
        return armed&&!busy&&captures<4&&now>=nextAllowed;
    }
    bool Accept(bool armed,bool busy,unsigned long long now) noexcept {
        if(!Ready(armed,busy,now))return false;
        nextAllowed=now+2500;
        ++captures;return true;
    }
};
}
