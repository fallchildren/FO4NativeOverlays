// Portable checks for the observe-only night-vision reader: synthetic memory.
//
// These exercise the exact template production uses with a bounds-enforcing
// READ. They are not engine reads, live NV capture or suppression evidence.
// Layout byte fingerprints and the real guarded reader remain native-only.
#include "../native/src/NightVision.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <map>
#include <string>
#include <vector>

namespace
{
	int checks = 0, failures = 0;
	constexpr std::uintptr_t formVtable = 0x14024A0F40ull;
	void Check(bool ok, const char* what)
	{
		++checks;
		if (!ok) { ++failures; std::printf("FAIL: %s\n", what); }
	}

	// Synthetic committed memory with hard bounds. A read must stay inside one
	// allocation, mirroring the native guard's per-region validation.
	struct Memory
	{
		std::map<std::uintptr_t, std::vector<unsigned char>> blocks;
		std::uintptr_t next{ 0x10000000 };

		std::uintptr_t Allocate(std::size_t size)
		{
			const auto address = next;
			next += (size + 0xfff) & ~std::size_t{ 0xfff };
			blocks[address].assign(size, 0);
			return address;
		}
		// Resolve an interior address to its containing allocation, exactly the
		// kind of check the native VirtualQuery guard performs per page.
		std::pair<std::vector<unsigned char>*, std::size_t> Locate(std::uintptr_t address) const
		{
			auto it = blocks.upper_bound(address);
			if (it == blocks.begin()) return { nullptr, 0 };
			--it;
			const auto offset = address - it->first;
			if (offset >= it->second.size()) return { nullptr, 0 };
			return { const_cast<std::vector<unsigned char>*>(&it->second), offset };
		}
		template <class T>
		void Put(std::uintptr_t base, std::size_t offset, const T& value)
		{
			auto [block, start] = Locate(base);
			if (!block || start + offset + sizeof(T) > block->size())
				throw std::out_of_range("synthetic write outside allocation");
			std::memcpy(block->data() + start + offset, &value, sizeof(value));
		}
		bool Read(const void* base, std::size_t offset, void* out, std::size_t size) const
		{
			const auto [block, start] = Locate(reinterpret_cast<std::uintptr_t>(base));
			if (!block || size > block->size() - start || offset > block->size() - start - size)
				return false;
			std::memcpy(out, block->data() + start + offset, size);
			return true;
		}
	};

	// Engine graph shape: TES with its inline {value,next} list root at +0xA0,
	// one node per active instance, one IMAD source form per instance.
	struct Fixture
	{
		Memory memory;
		std::uintptr_t tes{}, nodes{}, objects{}, sources{};

		explicit Fixture(std::size_t count)
		{
			const auto size = count ? count : 1;
			tes = memory.Allocate(0x100);
			nodes = memory.Allocate(0x10 * size);
			objects = memory.Allocate(0x60 * size);
			sources = memory.Allocate(0x40 * size);
			for (std::size_t i = 0; i < count; ++i) {
				// BSSimpleList stores the first value in the inline root; later
				// values live in heap nodes, so node i holds instance i+1.
				if (i + 1 < count) {
					memory.Put<std::uintptr_t>(Node(i), 0, Instance(i + 1));
					memory.Put<std::uintptr_t>(Node(i), ovl::kNightVisionListNext, i + 2 < count ? Node(i + 1) : 0);
				}
				memory.Put<std::uintptr_t>(Instance(i), 0, formVtable);
				memory.Put<std::uintptr_t>(Instance(i), ovl::kNightVisionInstanceSource, Source(i));
				Set(i, 0x02000C00u + static_cast<std::uint32_t>(i), 1.f, 0.f, 1.f, false, 0);
			}
			memory.Put<std::uintptr_t>(tes, ovl::kNightVisionTesList, count ? Instance(0) : 0);
			memory.Put<std::uintptr_t>(tes, ovl::kNightVisionTesList + ovl::kNightVisionListNext, count > 1 ? Node(0) : 0);
		}

		std::uintptr_t Node(std::size_t i) const { return nodes + i * 0x10; }
		std::uintptr_t Instance(std::size_t i) const { return objects + i * 0x60; }
		std::uintptr_t Source(std::size_t i) const { return sources + i * 0x40; }

		void Set(std::size_t i, std::uint32_t formID, float strength, float age, float duration,
			bool animatable, std::uint32_t flags, std::uint8_t formType = ovl::kNightVisionImadFormType)
		{
			memory.Put<float>(Instance(i), ovl::kNightVisionInstanceStrength, strength);
			memory.Put<float>(Instance(i), ovl::kNightVisionInstanceAge, age);
			memory.Put<std::uint32_t>(Instance(i), ovl::kNightVisionInstanceFlags, flags);
			memory.Put<std::uint32_t>(Source(i), ovl::kNightVisionFormID, formID);
			memory.Put<std::uint8_t>(Source(i), ovl::kNightVisionFormType, formType);
			memory.Put<std::uint8_t>(Source(i), ovl::kNightVisionModAnimatable, animatable ? 1 : 0);
			memory.Put<float>(Source(i), ovl::kNightVisionModDuration, duration);
		}

		void BreakNextNode() { memory.Put<std::uintptr_t>(tes, ovl::kNightVisionTesList + ovl::kNightVisionListNext, 0x10); }

		ovl::NightVisionProbeSample Read(double now = 1.) const
		{
			const auto read = [this](const void* base, std::size_t offset, void* out, std::size_t size) {
				return memory.Read(base, offset, out, size);
			};
			return ovl::ReadNightVisionInstances(read, reinterpret_cast<const void*>(tes), now, true, formVtable);
		}
	};
}

int main()
{
	// --- opt-in and exact text ----------------------------------------------
	Check(ovl::NightVisionProbeRequested("observe\n"), "exact observe opt-in is accepted");
	Check(!ovl::NightVisionProbeRequested("Observe\n"), "case changes do not opt in");
	Check(!ovl::NightVisionProbeRequested("observe\n\n"), "over-long/extra text does not opt in");
	Check(!ovl::NightVisionProbeRequested(""), "empty control file does not opt in");

	// --- time semantics -----------------------------------------------------
	{
		ovl::NightVisionInstanceSample s{};
		s.duration = 1.f; s.age = 5.f; s.animatable = false;
		Check(s.Time() == 0.f, "static records evaluate at time zero regardless of age");
		s.animatable = true;
		Check(s.Time() == 1.f, "animated records clamp age/duration to one");
		s.age = .5f; s.duration = 2.f;
		Check(std::abs(s.Time() - .25f) < 1e-6f, "animated records use age/duration");
		s.duration = 0.f;
		Check(s.Time() == 0.f, "invalid duration degrades to time zero");
	}

	// --- layout gate and missing TES ---------------------------------------
	{
		const Fixture fx(1);
		const auto read = [&fx](const void* base, std::size_t offset, void* out, std::size_t size) {
			return fx.memory.Read(base, offset, out, size);
		};
		const auto unverified = ovl::ReadNightVisionInstances(read, reinterpret_cast<const void*>(fx.tes), 1., false, formVtable);
		Check(!unverified.valid && std::string(unverified.status) == "layout-unverified",
			"unverified engine layout returns no samples");
		const auto missing = ovl::ReadNightVisionInstances(read, nullptr, 1., true, formVtable);
		Check(!missing.valid && std::string(missing.status) == "no-tes", "missing TES returns no samples");
	}

	// --- empty list ---------------------------------------------------------
	{
		const Fixture fx(0);
		const auto sample = fx.Read();
		Check(sample.valid && sample.count == 0 && std::string(sample.status) == "idle",
			"an empty active-modifier list is valid and idle");
	}

	// --- identity, filtering, values and ordering ---------------------------
	{
		Fixture fx(2);
		fx.Set(0, 0x001D16EA, .75f, .5f, 2.f, true, 0xB);
		fx.Set(1, 0x001E5DC3, 1.f, 0.f, 1.f, false, 0, 0x16); // not an IMAD form
		const auto sample = fx.Read(7.);
		Check(sample.valid && sample.count == 1 && sample.rejected == 1 && sample.nodes == 2,
			"non-IMAD sources are rejected while the IMAD instance is retained");
		Check(std::string(sample.status) == "active" && sample.timestamp == 7.,
			"active sample carries status and the supplied timestamp");
		const auto& s = sample.instances[0];
		Check(s.formID == 0x001D16EAu && std::abs(s.strength - .75f) < 1e-6f &&
				  std::abs(s.age - .5f) < 1e-6f && std::abs(s.duration - 2.f) < 1e-6f &&
				  s.animatable && s.flags == 0xBu,
			"instance strength/age/duration/animatable/flags are copied exactly");
		Check(std::abs(s.Time() - .25f) < 1e-6f, "retained instance keeps engine time semantics");
	}

	// --- deterministic ordering regardless of list order --------------------
	{
		Fixture fx(3);
		fx.Set(0, 0x03000003, 1.f, 0.f, 1.f, false, 0);
		fx.Set(1, 0x01000001, 1.f, 0.f, 1.f, false, 0);
		fx.Set(2, 0x02000002, 1.f, 0.f, 1.f, false, 0);
		const auto sample = fx.Read();
		Check(sample.count == 3 && sample.instances[0].formID == 0x01000001u &&
				  sample.instances[1].formID == 0x02000002u && sample.instances[2].formID == 0x03000003u,
			"samples are sorted by form ID for stable logging");
	}

	// --- change detection for bounded logging ------------------------------
	{
		Fixture fx(1);
		fx.Set(0, 0x02000C03, 1.f, .1f, 1.f, true, 0);
		const auto a = fx.Read();
		fx.Set(0, 0x02000C03, 1.f, .5f, 1.f, true, 0);
		Check(!ovl::NightVisionSetChanged(a, fx.Read()), "advancing age alone is not a set change");
		fx.Set(0, 0x02000C03, 1.005f, .5f, 1.f, true, 0);
		Check(!ovl::NightVisionSetChanged(a, fx.Read()), "sub-threshold strength jitter is not a set change");
		fx.Set(0, 0x02000C03, 1.2f, .5f, 1.f, true, 0);
		Check(ovl::NightVisionSetChanged(a, fx.Read()), "a strength change is reported");
		fx.Set(0, 0x02000C03, 1.2f, .5f, 1.f, false, 0);
		Check(ovl::NightVisionSetChanged(a, fx.Read()), "an animatable-flag change is reported");
		Fixture two(2);
		Check(ovl::NightVisionSetChanged(a, two.Read()), "a count change is reported");
	}

	// --- malformed values and bounded traversal ----------------------------
	{
		Fixture fx(1);
		const float bad[] = { std::nanf(""), INFINITY, -1.f };
		for (const float duration : bad) {
			fx.Set(0, 0x02000C03, 1.f, 0.f, duration, true, 0);
			const auto sample = fx.Read();
			Check(sample.valid && sample.count == 0 && sample.rejected == 1,
				"non-finite or negative duration is rejected, not logged");
		}
		fx.Set(0, 0x02000C03, std::nanf(""), 0.f, 1.f, true, 0);
		Check(fx.Read().count == 0, "non-finite strength is rejected");
		fx.Set(0, 0, 1.f, 0.f, 1.f, true, 0);
		Check(fx.Read().count == 0, "a zero form ID is rejected");
	}
	{
		Fixture fx(2);
		fx.Set(1, 0x02000C04, 1.f, 0.f, 1.f, false, 0);
		fx.BreakNextNode();
		const auto sample = fx.Read();
		Check(sample.count == 1 && std::string(sample.status) == "node-unreadable",
			"an unreadable next node stops traversal but retains earlier instances");
	}
	{
		Fixture fx(ovl::kNightVisionMaxInstances + 2);
		const auto sample = fx.Read();
		Check(sample.count == ovl::kNightVisionMaxInstances && sample.truncated &&
				  sample.nodes >= ovl::kNightVisionMaxInstances,
			"instance count is bounded and truncation is explicit");
	}

	{
		Fixture fx(1);
		fx.memory.Put<std::uintptr_t>(fx.Instance(0), 0, formVtable + 8);
		bool readSource = false;
		const auto read = [&](const void* base, std::size_t offset, void* out, std::size_t size) {
			if (reinterpret_cast<std::uintptr_t>(base) == fx.Instance(0) &&
				offset == ovl::kNightVisionInstanceSource) readSource = true;
			return fx.memory.Read(base, offset, out, size);
		};
		const auto sample = ovl::ReadNightVisionInstances(read, reinterpret_cast<const void*>(fx.tes), 1., true, formVtable);
		Check(sample.rejected == 1 && sample.count == 0 && !readSource,
			"non-form instances are rejected before source storage is accessed");
	}
	{
		// Rejected entries must still obey the traversal bound, not only the
		// output capacity. A cyclic list cannot hang the render thread.
		Fixture fx(2);
		fx.memory.Put<std::uintptr_t>(fx.Instance(0), 0, 0);
		fx.memory.Put<std::uintptr_t>(fx.Instance(1), 0, 0);
		fx.memory.Put<std::uintptr_t>(fx.Node(0), ovl::kNightVisionListNext, fx.Node(0));
		const auto sample = fx.Read();
		Check(sample.truncated && sample.nodes == ovl::kNightVisionMaxListNodes && sample.count == 0,
			"cyclic rejected entries hit the node bound with explicit truncation");
	}
	{
		Fixture fx(1);
		fx.memory.Put<std::uint8_t>(fx.Source(0), ovl::kNightVisionModAnimatable, 2);
		Check(fx.Read().rejected == 1, "invalid animatable byte is rejected");
		ovl::NightVisionProbeSample a{}, b{};
		b.valid = true;
		Check(ovl::NightVisionSetChanged(a,b), "validity changes are detected even with no sources");
	}

	std::printf("%s: %d checks, %d failure(s)\n", failures ? "FAIL" : "PASS", checks, failures);
	return failures ? 1 : 0;
}
