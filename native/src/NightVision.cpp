#include "NightVision.h"

#if defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
// Shipping material-only flavour: no engine-memory reader is compiled in.
namespace ovl
{
	void EnableNightVisionProbe(bool) noexcept {}
	void PollNightVisionProbe() noexcept {}
	NightVisionProbeSample ReadNightVisionProbe() { return {}; }
	bool NightVisionLayoutVerified() noexcept { return false; }
	const char* NightVisionLayoutReason() noexcept { return "compiled-out-material-only"; }
}
#else
// CommonLib first: REX/W32 rejects being included after any Windows header.
#include "RE/Fallout.h"
#include "REX/LOG.h"

#include <windows.h>

#include <chrono>
#include <cstring>
#include <mutex>

namespace ovl
{
	namespace
	{
		std::mutex mutex;
		NightVisionProbeSample latest;
		std::uint32_t frameCounter{};
		bool enabled{ false };
		bool layoutChecked{};
		bool layoutOk{};
		const char* layoutReason{ "unchecked" };

		double Now()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// Committed, readable, non-guard pages only. Same policy as the engine
		// lighting reader. Defensive, not a lifetime guarantee.
		bool Readable(const void* address, std::size_t size) noexcept
		{
			const auto start = reinterpret_cast<std::uintptr_t>(address);
			if (start < 0x10000 || size == 0 || start + size < start) return false;
			MEMORY_BASIC_INFORMATION info{};
			if (VirtualQuery(address, &info, sizeof(info)) != sizeof(info)) return false;
			if (info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD)) return false;
			const auto access = info.Protect & 0xff;
			if (access != PAGE_READONLY && access != PAGE_READWRITE && access != PAGE_WRITECOPY &&
				access != PAGE_EXECUTE_READ && access != PAGE_EXECUTE_READWRITE && access != PAGE_EXECUTE_WRITECOPY) return false;
			const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
			return start + size <= regionEnd;
		}

		bool SafeRead(const void* base, std::size_t offset, void* value, std::size_t size) noexcept
		{
			const auto address = reinterpret_cast<std::uintptr_t>(base);
			if (!base || !value || offset > UINTPTR_MAX - address) return false;
			const auto* source = reinterpret_cast<const void*>(address + offset);
			if (!Readable(source, size)) return false;
			std::memcpy(value, source, size);
			return true;
		}

		struct Fingerprint {
			REL::ID id;
			std::size_t offset;
			const unsigned char* bytes;
			std::size_t size;
			const char* meaning;
		};

		constexpr unsigned char kStrengthRead[]{ 0xf3, 0x0f, 0x10, 0x51, 0x10 };  // movss xmm2,[rcx+10h]
		constexpr unsigned char kSourceRead[]{ 0x48, 0x8b, 0x41, 0x28 };          // mov rax,[rcx+28h]
		constexpr unsigned char kAgeRead[]{ 0xf3, 0x0f, 0x10, 0x49, 0x20 };       // movss xmm1,[rcx+20h]
		constexpr unsigned char kAnimatableRead[]{ 0x80, 0x79, 0x20, 0x00 };      // cmp byte [rcx+20h],0
		constexpr unsigned char kDurationRead[]{ 0xf3, 0x0f, 0x5e, 0x71, 0x24 };  // divss xmm6,[rcx+24h]
		constexpr unsigned char kListOffset[]{ 0x48, 0x81, 0xc6, 0xa0, 0x00, 0x00, 0x00 }; // add rsi,0A0h

		// Instances are applied through 2199902; evaluation is 2199986; the form
		// trigger walks TES+0xA0 (2199906). Only critical instructions are pinned,
		// not whole function bodies.
		const Fingerprint kFingerprints[]{
			{ REL::ID(2199902), 0x00, kStrengthRead, sizeof(kStrengthRead), "instance strength at +10h" },
			{ REL::ID(2199902), 0x13, kSourceRead, sizeof(kSourceRead), "instance source at +28h" },
			{ REL::ID(2199902), 0x20, kAgeRead, sizeof(kAgeRead), "instance age at +20h" },
			{ REL::ID(2199986), 0x1A, kAnimatableRead, sizeof(kAnimatableRead), "modifier animatable at +20h" },
			{ REL::ID(2199986), 0x58, kDurationRead, sizeof(kDurationRead), "modifier duration at +24h" },
			{ REL::ID(2199906), 0xB9, kListOffset, sizeof(kListOffset), "active modifier list at TES+0A0h" },
		};

		bool VerifyLayout(const char*& reason) noexcept
		{
			for (const auto& f : kFingerprints) {
				const auto base = reinterpret_cast<const unsigned char*>(f.id.address());
				if (!base || !Readable(base + f.offset, f.size) ||
					std::memcmp(base + f.offset, f.bytes, f.size) != 0) {
					reason = f.meaning;
					return false;
				}
			}
			// Verify the TES singleton binding, not just the list's field offset.
			const auto load = REL::ID(2199906).address() + 0xB2;
			unsigned char instruction[7]{};
			if (!SafeRead(reinterpret_cast<const void*>(load), 0, instruction, sizeof(instruction)) ||
				instruction[0] != 0x48 || instruction[1] != 0x8b || instruction[2] != 0x35) {
				reason = "TES singleton instruction";
				return false;
			}
			std::int32_t displacement{};
			std::memcpy(&displacement, instruction + 3, sizeof(displacement));
			if (load + 7 + displacement != REL::ID(2698044).address()) {
				reason = "TES singleton binding";
				return false;
			}
			std::uintptr_t apply{};
			if (!SafeRead(reinterpret_cast<const void*>(REL::ID(1223703).address()),
				0x29 * sizeof(std::uintptr_t), &apply, sizeof(apply)) || apply != REL::ID(2199902).address()) {
				reason = "form-instance vtable Apply";
				return false;
			}
			reason = "fingerprints-ok";
			return true;
		}

		// One SEH region, POD locals only. Nested handlers or lock objects inside a
		// handler here crash the current clang-cl code generator.
		NightVisionProbeSample CaptureNightVision(bool& ok) noexcept
		{
			NightVisionProbeSample sample{};
			__try {
				if (!layoutChecked) {
					layoutOk = VerifyLayout(layoutReason);
					layoutChecked = true;
				}
				ok = layoutOk;
				if (layoutOk) {
					std::uintptr_t tes{};
					if (SafeRead(reinterpret_cast<const void*>(REL::ID(2698044).address()), 0, &tes, sizeof(tes))) {
						sample = ReadNightVisionInstances(SafeRead,
							reinterpret_cast<const void*>(tes), Now(), true, REL::ID(1223703).address());
					} else {
						sample.timestamp = Now();
						sample.status = "singleton-unreadable";
					}
				} else {
					sample.timestamp = Now();
					sample.status = layoutReason;
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				sample = {};
				sample.timestamp = Now();
				sample.status = "fault";
				ok = false;
			}
			return sample;
		}
	}

	void EnableNightVisionProbe(bool value) noexcept
	{
		std::scoped_lock lock(mutex);
		if (enabled == value) return;
		enabled = value;
		latest = {};
		frameCounter = 0;
		layoutChecked = layoutOk = false;
		layoutReason = "unchecked";
		latest.status = value ? "waiting" : "disabled";
		REX::INFO("night vision probe {} (observe-only; no suppression, shader or source change)",
			value ? "enabled" : "disabled");
	}

	void PollNightVisionProbe() noexcept
	{
		// Serialize capture, enable/reset and publication: disabling cannot be
		// followed by an old in-flight sample, nor can two readers race layout state.
		std::scoped_lock lock(mutex);
		if (!enabled) return;
		bool ok{};
		auto sample = CaptureNightVision(ok);
		sample.layoutVerified = ok;
		sample.frame = ++frameCounter;

		latest = sample;
	}

	NightVisionProbeSample ReadNightVisionProbe()
	{
		std::scoped_lock lock(mutex);
		return latest;
	}

	bool NightVisionLayoutVerified() noexcept
	{
		std::scoped_lock lock(mutex);
		return layoutOk;
	}

	const char* NightVisionLayoutReason() noexcept
	{
		std::scoped_lock lock(mutex);
		return layoutReason;
	}
}
#endif
