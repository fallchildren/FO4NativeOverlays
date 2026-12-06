#pragma once
namespace ovl {
// Edge-triggered diagnostic ownership. Never steal an existing API capture,
// restart every frame, or leave collection enabled indefinitely.
struct DiagnosticCapture {
    enum class Action {None,Start,Sample,Stop,Busy};
    bool requested{},owned{};
    double until{},nextSample{};
    Action Update(bool request,bool enabled,double now) noexcept {
        if(request!=requested) {
            requested=request;
            if(!request && owned){owned=false;return enabled?Action::Stop:Action::None;}
            if(request) {
                if(enabled)return Action::Busy;
                owned=true;until=now+30;nextSample=now+5;return Action::Start;
            }
        }
        if(owned) {
            if(!enabled){owned=false;return Action::None;} // external API cancelled
            if(now>=until){owned=false;return Action::Stop;}
            if(now>=nextSample){nextSample=now+5;return Action::Sample;}
        }
        return Action::None;
    }
};
}
