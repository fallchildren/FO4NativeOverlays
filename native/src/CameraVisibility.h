#pragma once
#include <algorithm>
#include <cmath>
namespace ovl {
// FO4 CameraStates: first person=0, third person=8. Camera-specific artwork
// must not survive PCTransition/tween/free/unknown states while Papyrus catches
// up. Both modes explicitly enabled opts out of camera filtering.
constexpr bool CameraPolicyAllows(bool firstPerson,bool thirdPerson,int state) noexcept {
    if(firstPerson && thirdPerson)return true;
    return (firstPerson && state==0) || (thirdPerson && state==8);
}
// Camera visibility is separate from the instance's requested opacity. Hiding
// is immediate; entering an allowed camera fades on native frame time. Observe
// at the draw boundary as well as Update so rapid switches cannot miss an edge.
class CameraVisibilityTransition {
public:
    void Observe(bool permitted,bool unrestricted=false) noexcept {
        if(unrestricted){_permitted=true;_progress=1.f;return;}
        if(!permitted){_permitted=false;_progress=0.f;return;}
        if(!_permitted){_permitted=true;_progress=0.f;}
    }
    void Update(bool permitted,bool unrestricted,float dt,float seconds=.2f) noexcept {
        Observe(permitted,unrestricted);
        if(!_permitted || unrestricted)return;
        if(!std::isfinite(seconds) || seconds<=0){_progress=1.f;return;}
        if(std::isfinite(dt) && dt>0)_progress=std::min(1.f,_progress+std::min(dt,.25f)/seconds);
    }
    float Alpha() const noexcept {return _progress*_progress*(3.f-2.f*_progress);}
private:
    float _progress{};
    bool _permitted{};
};
}
