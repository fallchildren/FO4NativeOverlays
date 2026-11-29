#pragma once
#include <algorithm>
#include <cmath>

namespace ovl {
struct WeatherSample {
  float rain{}; // transition-weighted classification, not measured rain density
  bool outdoors{}, valid{};
  double timestamp{};
  float cover{}; // 0 = open sky, 1 = fully occluded above the camera
  bool Fresh(double now) const noexcept {
    return valid && std::isfinite(rain) && rain >= 0 && rain <= 1 &&
           std::isfinite(cover) && cover >= 0 && cover <= 1 &&
           std::isfinite(now) && std::isfinite(timestamp) && timestamp > 0 &&
           now >= timestamp && now - timestamp <= 1;
  }
};
inline float WeatherRainAmount(bool outgoingRain, bool currentRain,
                               float transition) noexcept {
  if (!std::isfinite(transition))
    return 0;
  const float p = std::clamp(transition, 0.f, 1.f);
  return (outgoingRain ? 1 - p : 0) + (currentRain ? p : 0);
}

struct Rain {
  bool enabled{};    // Papyrus permission; defaults off for each new instance
  float exposure{1}; // Papyrus shelter override; weather still gates production
  float wetness{}, rate{}, clock{};
  void Reset() noexcept { wetness = rate = clock = 0; }
  bool SetExposure(float value) noexcept {
    if (!std::isfinite(value))
      return false;
    exposure = std::clamp(value, 0.f, 1.f);
    return true;
  }
  void Update(float dt, const WeatherSample &weather, double now,
              bool animate) noexcept {
    if (!std::isfinite(dt) || dt <= 0)
      return;
    if (dt > .2f) {
      // Do not evaporate existing water or jump stream positions on a hitch.
      rate = 0;
      return;
    }
    const float target = enabled && weather.Fresh(now) && weather.outdoors
                             ? weather.rain * exposure *
                                   (1.f - std::clamp(weather.cover, 0.f, 1.f))
                             : 0;
    rate +=
        (target - rate) * (1 - std::exp(-dt / (target > rate ? .6f : 1.5f)));
    wetness += (target - wetness) *
               (1 - std::exp(-dt / (target > wetness ? 1.5f : 12.f)));
    rate = std::clamp(rate, 0.f, 1.f);
    wetness = std::clamp(wetness, 0.f, 1.f);
    // Gate erosion/flow on incoming rain, NOT the smoothed visual rate. That
    // rate retains a ~6-second tail after shelter entry; advancing through it
    // wraps Toadstorm's erosion phase and reveals fresh drops while drying.
    // Keep the rate/wetness envelopes above for the accepted smooth fade.
    if (animate && target > .02f)
      clock += dt;
  }
};
} // namespace ovl
