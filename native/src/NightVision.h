#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ovl
{
// Observe-only night-vision probe.
//
// No hook and no Papyrus API: the engine's own active image-space modifier list
// is read once per drawn frame at the existing UI-entry draw point. Nothing is
// suppressed, replaced or written. This exists to establish which sources are
// active, their engine strength/age and their record timing before a lens-only
// replacement is designed. Every engine pointer is copied through guarded reads
// and never retained.
//
// Offsets below are verified against 1.11.240 engine instructions by
// NightVisionLayoutVerified(): the modifier-instance Apply reads strength/age/
// source, the source evaluator reads the animatable flag/duration, and the
// trigger path walks the TES list. Layout identity is defensive evidence, not a
// lifetime guarantee.

inline constexpr unsigned kNightVisionMaxInstances = 24;
inline constexpr std::size_t kNightVisionMaxListNodes = 64;

// TES::activeImageSpaceModifiers is a BSSimpleList<NiPointer<...>> stored as an
// inline { value, next } root node at TES+0xA0.
inline constexpr std::size_t kNightVisionTesList = 0xA0;
inline constexpr std::size_t kNightVisionListNext = 0x08;

// TESForm::formID / formType, and ImageSpaceModifierInstance /
// TESImageSpaceModifier fields used below.
inline constexpr std::size_t kNightVisionFormID = 0x14;
inline constexpr std::size_t kNightVisionFormType = 0x1A;
inline constexpr std::size_t kNightVisionInstanceStrength = 0x10;
inline constexpr std::size_t kNightVisionInstanceAge = 0x20;
inline constexpr std::size_t kNightVisionInstanceFlags = 0x24;
inline constexpr std::size_t kNightVisionInstanceSource = 0x28;
inline constexpr std::size_t kNightVisionModAnimatable = 0x20;
inline constexpr std::size_t kNightVisionModDuration = 0x24;
inline constexpr std::uint8_t kNightVisionImadFormType = 0x5D; // ENUM_FORM_ID::kIMAD

struct NightVisionInstanceSample {
	std::uint32_t formID{}, flags{};
	float strength{}, age{}, duration{};
	bool animatable{};

	// The engine evaluates static (non-animatable) records at time zero; their
	// trailing neutral key is not a one-second fade. Animated records use
	// clamped age/duration.
	float Time() const noexcept
	{
		if (!animatable)
			return 0.f;
		if (!std::isfinite(age) || !std::isfinite(duration) || duration <= 0.f)
			return 0.f;
		return std::clamp(age / duration, 0.f, 1.f);
	}
};

struct NightVisionProbeSample {
	std::array<NightVisionInstanceSample, kNightVisionMaxInstances> instances{};
	std::uint32_t count{}, nodes{}, rejected{}, frame{};
	double timestamp{};
	bool valid{}, truncated{}, layoutVerified{};
	const char* status{ "unavailable" };
};

inline bool NightVisionNumbersClose(float a, float b, float epsilon) noexcept
{
	return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= epsilon;
}

// Presence/strength/flag changes are worth logging immediately; age advances
// every frame and is reported by the periodic summary instead.
inline bool NightVisionInstanceChanged(const NightVisionInstanceSample& a,
	const NightVisionInstanceSample& b) noexcept
{
	return a.formID != b.formID || a.animatable != b.animatable || a.flags != b.flags ||
		   !NightVisionNumbersClose(a.strength, b.strength, .01f) ||
		   !NightVisionNumbersClose(a.duration, b.duration, .001f);
}

inline bool NightVisionSetChanged(const NightVisionProbeSample& a,
	const NightVisionProbeSample& b) noexcept
{
	if (a.valid != b.valid || a.truncated != b.truncated || a.layoutVerified != b.layoutVerified ||
		a.count != b.count)
		return true;
	for (std::uint32_t i = 0; i < a.count; ++i) {
		if (NightVisionInstanceChanged(a.instances[i], b.instances[i]))
			return true;
	}
	return false;
}

// Exact, bounded developer opt-in; no implicit activation.
inline bool NightVisionProbeRequested(std::string_view text)
{
	return text == "observe" || text == "observe\n" || text == "observe\r\n";
}

// Portable core shared by the real guarded reader and synthetic-memory tests.
// Read must copy only accessible bytes and return false on failure. Tolerates
// unreadable tails, filters non-IMAD sources and never retains engine pointers.
template <class Read>
NightVisionProbeSample ReadNightVisionInstances(Read&& read, const void* tes, double now,
	bool layoutVerified, std::uintptr_t formInstanceVtable)
{
	NightVisionProbeSample out{};
	out.timestamp = now;
	out.layoutVerified = layoutVerified;
	if (!layoutVerified || !formInstanceVtable) {
		out.status = "layout-unverified";
		return out;
	}
	if (!tes) {
		out.status = "no-tes";
		return out;
	}

	void* instance = nullptr;
	void* next = nullptr;
	if (!read(tes, kNightVisionTesList, &instance, sizeof(instance)) ||
		!read(tes, kNightVisionTesList + kNightVisionListNext, &next, sizeof(next))) {
		out.status = "list-unreadable";
		return out;
	}

	bool complete = true;
	for (std::size_t i = 0; i < kNightVisionMaxListNodes; ++i) {
		if (!instance && !next)
			break;
		if (instance) {
			++out.nodes;
			std::uintptr_t vtable{};
			void* source = nullptr;
			std::uint32_t formID{};
			std::uint8_t formType{};
			std::uint8_t animatable{};
			float duration{};
			NightVisionInstanceSample sample{};
			// The list also contains temporary/non-form instances. Never interpret
			// their unrelated +28h storage as a TESImageSpaceModifier pointer.
			bool ok = read(instance, 0, &vtable, sizeof(vtable)) && vtable == formInstanceVtable &&
					  read(instance, kNightVisionInstanceSource, &source, sizeof(source)) && source &&
					  read(source, kNightVisionFormID, &formID, sizeof(formID)) &&
					  read(source, kNightVisionFormType, &formType, sizeof(formType)) &&
					  formType == kNightVisionImadFormType &&
					  read(source, kNightVisionModAnimatable, &animatable, sizeof(animatable)) &&
					  read(source, kNightVisionModDuration, &duration, sizeof(duration)) &&
					  read(instance, kNightVisionInstanceStrength, &sample.strength, sizeof(float)) &&
					  read(instance, kNightVisionInstanceAge, &sample.age, sizeof(float)) &&
					  read(instance, kNightVisionInstanceFlags, &sample.flags, sizeof(sample.flags));
			if (ok) {
				ok = animatable <= 1 && formID != 0 && std::isfinite(duration) && duration >= 0.f && duration <= 1e4f &&
					 std::isfinite(sample.strength) && std::abs(sample.strength) <= 1e4f &&
					 std::isfinite(sample.age) && std::abs(sample.age) <= 1e7f;
			}
			if (!ok) {
				++out.rejected;
			} else if (out.count >= kNightVisionMaxInstances) {
				out.truncated = true;
			} else {
				sample.formID = formID;
				sample.duration = duration;
				sample.animatable = animatable != 0;
				out.instances[out.count++] = sample;
			}
		}
		if (!next)
			break;
		if (i + 1 == kNightVisionMaxListNodes) {
			out.truncated = true;
			break;
		}
		if (!read(next, 0, &instance, sizeof(instance)) ||
			!read(next, kNightVisionListNext, &next, sizeof(next))) {
			out.status = "node-unreadable";
			complete = false;
			break;
		}
	}

	// Deterministic log order; instances render in engine list order regardless.
	std::sort(out.instances.begin(), out.instances.begin() + out.count,
		[](const auto& a, const auto& b) { return a.formID < b.formID; });
	out.valid = complete;
	if (complete) out.status = out.count ? "active" : "idle";
	return out;
}

// Native side (guarded, Windows-only). The material-only flavour reports
// unavailable rather than reading engine memory.
void EnableNightVisionProbe(bool enabled) noexcept;
void PollNightVisionProbe() noexcept;
NightVisionProbeSample ReadNightVisionProbe();
bool NightVisionLayoutVerified() noexcept;
const char* NightVisionLayoutReason() noexcept;
}
