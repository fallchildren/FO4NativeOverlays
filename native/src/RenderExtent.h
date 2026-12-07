#pragma once
#include <cmath>

namespace ovl {
struct RenderExtent {
    unsigned width{}, height{};
};

// A scene allocation can be output-sized while FSR/DLSS renders only into
// its top-left subrectangle. Use the viewport observed at this draw boundary,
// never a cached quality-mode multiplier or an assumed physical RT index.
// This path deliberately supports only a single, zero-origin viewport with
// the target's aspect ratio. Fractional dimensions round to pixels for private
// copies. Unknown layouts retain legacy size.
inline RenderExtent SelectRenderExtent(unsigned targetWidth, unsigned targetHeight,
    unsigned viewportCount, float x, float y, float width, float height) noexcept {
    const RenderExtent full{targetWidth,targetHeight};
    if(!targetWidth || !targetHeight || viewportCount!=1 ||
        !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) ||
        x!=0.f || y!=0.f || width<1.f || height<1.f ||
        width>float(targetWidth) || height>float(targetHeight))return full;
    const float w=std::round(width),h=std::round(height);
    if(double(w)>targetWidth || double(h)>targetHeight)return full;
    // Allow one pixel of upscaler dimension rounding, not unrelated shadow or
    // reflection viewports left in the immediate context.
    const double aspect=double(targetWidth)/targetHeight;
    if(std::abs(double(w)-double(h)*aspect)>1.0+aspect)return full;
    return {static_cast<unsigned>(w),static_cast<unsigned>(h)};
}
} // namespace ovl
