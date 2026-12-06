#pragma once
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ovl
{
// Diagnostic contract only, not a frozen consumer configuration schema.
inline constexpr std::size_t kNVEvalMaxSources = 64;
inline constexpr std::size_t kNVEvalQueueSize = 128;
struct NVEvalSourceSpec {
	std::string plugin;
	std::uint32_t localID{};
};

// Exact plugin|local-hex identities; never runtime prefixes, fuzzy names or wildcards.
inline bool ParseNVEvalSources(std::string_view text, std::vector<NVEvalSourceSpec>& out)
{
	out.clear();
	if (text.size() > 8192) return false;
	while (!text.empty()) {
		const auto end = text.find('\n');
		auto line = text.substr(0, end);
		text = end == text.npos ? std::string_view{} : text.substr(end + 1);
		if (const auto hash = line.find('#'); hash != line.npos) line = line.substr(0, hash);
		while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.remove_suffix(1);
		if (line.empty()) continue;
		const auto bar = line.find('|');
		if (bar == line.npos || bar == 0 || bar > 120) return false;
		const auto plugin = line.substr(0, bar), hex = line.substr(bar + 1);
		// Filenames may contain internal spaces; reject path syntax and control bytes.
		if (hex.empty() || hex.size() > 6 || plugin.find_first_of("/\\:*?\t") != plugin.npos ||
			plugin.front() == ' ' || plugin.back() == ' ') return false;
		if (!plugin.ends_with(".esm") && !plugin.ends_with(".esp") && !plugin.ends_with(".esl")) return false;
		for (unsigned char c : plugin) if (c < 0x20 || c > 0x7e) return false;
		std::uint32_t id{};
		const auto r = std::from_chars(hex.data(), hex.data() + hex.size(), id, 16);
		if (r.ec != std::errc{} || r.ptr != hex.data() + hex.size() || !id) return false;
		if (out.size() >= kNVEvalMaxSources) return false;
		out.push_back({std::string(plugin), id});
	}
	return true;
}
inline bool NVEvalRequested(std::string_view text)
{
	return text == "evaluate" || text == "evaluate\n" || text == "evaluate\r\n";
}

// Engine ImageSpaceBaseData: 9 HDR floats, 3 cinematic, alpha/R/G/B tint,
// 6 DOF. The accumulator consumes mult/add blocks and the 20-float ModData.
// Copy raw blocks; scalar mult/add are NOT yet blended by accumulator strength.
// Tint is special: the pinned helper accumulates mult[12..15] directly;
// it does not apply merge strength or the additive tint lanes a second time.
struct NVEvalSample {
	std::array<float,22> mult{}, add{};
	std::array<float,20> mod{};
	std::uint64_t sequence{}, generation{}, uiSeen{};
	std::uintptr_t accumulator{};
	bool suppressed{};
	double timestamp{};
	std::uint32_t sourceSlot{}, formID{}, threadID{}, entryFrame{}, mergeFrame{}, depth{};
	std::uint32_t evalCallerRva{}, mergeCallerRva{};
	float age{}, duration{}, strength{}, mergeStrength{};
	bool animatable{}, target{}, scene{};
};
static_assert(sizeof(std::array<float,22>) == 0x58);
static_assert(sizeof(std::array<float,20>) == 0x50);
inline bool NVEvalFinite(const NVEvalSample& s)
{
	if (!std::isfinite(s.age) || !std::isfinite(s.duration) || s.duration < 0 ||
		!std::isfinite(s.strength) || !std::isfinite(s.mergeStrength)) return false;
	for (float f : s.mult) if (!std::isfinite(f)) return false;
	for (float f : s.add) if (!std::isfinite(f)) return false;
	for (float f : s.mod) if (!std::isfinite(f)) return false;
	return true;
}

// Renderer-facing replacement state, current or immediately preceding engine
// frame, same thread/session only (evaluation may follow UI entry). With
// simultaneous sources, retain an already-replaced source and forward the rest;
// do not bootstrap an ambiguous selection. The proof never authorizes a different
// source, accumulator or session.
struct NVReplacementState {
	bool active{}, fromSource{};
	float strength{}; // evaluated merge strength, emission activation only (not another tint weight)
	std::uint32_t sourceLocal{}, sourceSlot{}, formID{}, threadID{}, frame{};
	std::uint64_t generation{}, sequence{};
	bool suppressed{}; // this sample's engine contribution was actually withheld
	float tint[4]{}, grading[3]{ 1.f, 1.f, 1.f }, add[3]{};
	double age{};
};
bool ReadNVReplacementState(double now, NVReplacementState& out);
// Rendering side submits the exact sampled source proof. The first frame copies
// engine NV unchanged (bootstrap); subsequent evaluated contributions may be
// withheld only for that proof's source/thread/manager/session. Revocation restores
// original forwarding on the next evaluation, not pixels already rendered.
void MarkNVReplacementDrawn(double now, const NVReplacementState& state);
void RevokeNVReplacementDrawn();
void SetNVReplacementRequested(bool enabled);
bool NVReplacementRequested();
int NVReplacementMode(); // 0 grade, 1 raw world (A/B), 2 flat grey (A/B)
bool NVSuppressionActive(double now);

// These only manage diagnostics. There is no activation/permission Papyrus API.
// Installation is startup-only, opt-in, after game data is available. Hooks stay
// installed as pass-throughs if disabled; no live trampoline destruction.
void InstallNightVisionEvaluationProbe();
void TickNightVisionEvaluationProbe(); // UI entry even with no drawable overlay
void ResetNightVisionEvaluationProbe(bool sessionAllowed);

#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
struct NVEvalTestStats {
	std::uint64_t evaluations{}, recognized{}, merges{}, captured{}, rejected{}, dropped{}, callerMismatch{};
};
std::size_t DrainNVEvalTestSamples(NVEvalSample* out,std::size_t capacity);
NVEvalTestStats ReadNVEvalTestStats();
std::uint64_t ReadNVEvalSuppressedCount();
void EnableNVEvalTestProbe(bool value);
std::uint32_t NVEvalTestDepth();
#endif
}
