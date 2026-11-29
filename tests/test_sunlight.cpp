// Actual portable production reader with bounded synthetic engine memory.
// Does not certify Windows SEH, task scheduling or live engine semantics.
#include "../native/src/SunLightReader.h"
#include <array>
#include <cstring>
#include <cstdio>
#include <span>
#include <limits>

namespace {
int checks{}, failures{};
void Check(bool ok, const char* name) { ++checks; if (!ok) ++failures;
	std::printf("%s %s\n",ok ? "PASS" : "FAIL",name); }
struct Memory {
	std::array<std::byte,0x480> sky{};
	std::array<std::byte,0x58> sun{};
	std::array<std::byte,0x190> primary{}, cloud{};
	std::array<std::byte,0x120> base{}, glare{};
	std::uintptr_t denied{};
	int reads{};
	static constexpr ovl::SunVtables types{0x1110,0x2220,0x3330};
	template<class T, std::size_t N> void Put(std::array<std::byte,N>& buffer, std::size_t offset, T value) {
		std::memcpy(buffer.data()+offset,&value,sizeof(value));
	}
	void Init() {
		sky.fill({}); sun.fill({}); primary.fill({}); cloud.fill({}); base.fill({}); glare.fill({}); denied=0; reads=0;
		Put(sky,0x80,sun.data()); Put(sun,0,types.sun);
		Put(sun,0x38,primary.data()); Put(sun,0x40,cloud.data());
		Put(sun,0x10,base.data()); Put(sun,0x18,glare.data());
		Put(base,0,types.billboard); Put(glare,0,types.billboard);
		for (auto* light : {&primary,&cloud}) {
			Put(*light,0,types.light);
			for (auto offset : {0x30,0x70}) for (int r=0;r<3;++r) Put(*light,offset+r*16+r*4,1.f);
			for (auto offset : {0x12C,0x130,0x134,0x144}) Put(*light,offset,1.f);
		}
	}
	bool Read(const void* owner, std::size_t offset, void* value, std::size_t count) {
		++reads;
		const auto address=reinterpret_cast<std::uintptr_t>(owner);
		if(offset>UINTPTR_MAX-address) return false;
		const auto p=address+offset;
		if(count>UINTPTR_MAX-p || (denied>=p && denied<p+count)) return false;
		const std::span<const std::byte> regions[]{sky,sun,primary,cloud,base,glare};
		for(auto region : regions) {
			const auto start=reinterpret_cast<std::uintptr_t>(region.data());
			if(p>=start && p+count<=start+region.size()) { std::memcpy(value,reinterpret_cast<const void*>(p),count); return true; }
		}
		return false;
	}
	ovl::SunLightSample Sample(bool layout=true, const void* owner=nullptr) {
		return ovl::ReadSunLightMemory([this](const void* p,std::size_t off,void* dst,std::size_t n){return Read(p,off,dst,n);},
			owner ? owner : sky.data(),types,10.,layout);
	}
};
}
int main() {
	Memory m; m.Init(); auto s=m.Sample();
	Check(s.valid && s.status==ovl::SunReadStatus::Ready,"main plus cloud lights accepted");
	Check(s.sunVerified && s.lightVerified && s.cloudVerified,"independent Sun/main/cloud identities");
	Check(s.nodeVerified && s.nodeOffset==0x10,"two billboard nodes do not make base node ambiguous");
	Check(s.valid && s.translateValid && s.local[0]==0 && s.world[2]==0,"zero local/world light translations accepted");
	Check(s.skyOffset==0x80 && s.sunOffset==0x38,"correct containing field roles");
	Check(s.localRotationValid && s.worldRotationValid,"padded 3x4 rotations decoded");
	Check(s.Fresh(10.5) && !s.Fresh(11.01) && !s.Fresh(9),"actual reader freshness");
	m.Put(m.cloud,0x12C,9.f); s=m.Sample();
	Check(s.valid && s.diffuse[0]==1.f,"main light colour never substituted by cloud colour");
	m.Put(m.sun,0x38,static_cast<void*>(nullptr)); s=m.Sample();
	Check(!s.valid && s.cloudVerified && !s.lightVerified && s.status==ovl::SunReadStatus::MainLightMissingOrWrongType,"cloud cannot stand in for missing primary");
	m.Init(); m.Put(m.primary,0,Memory::types.billboard); s=m.Sample();
	Check(!s.valid && s.sunVerified && !s.lightVerified,"wrong primary vtable rejected");
	m.Init(); m.Put(m.sun,0x40,static_cast<void*>(nullptr)); m.Put(m.sun,0x10,static_cast<void*>(nullptr)); s=m.Sample();
	Check(s.valid && !s.cloudVerified && !s.nodeVerified && s.nodeOffset==-1,"optional cloud/base-node absence does not invalidate main light");
	m.Init(); m.Put(m.sky,0x88,m.sun.data()); s=m.Sample();
	Check(!s.valid && s.skyOffset==-1 && s.status==ovl::SunReadStatus::SunMissingOrAmbiguous,"ambiguous Sky Sun pointers fail closed");
	m.Init(); m.Put(m.sun,0,Memory::types.light); s=m.Sample();
	Check(!s.valid && !s.sunVerified && s.sunOffset==-1,"missing/wrong Sun identity has no fabricated offsets");
	m.Init(); s=m.Sample(false);
	Check(!s.valid && !s.layoutVerified && m.reads==0 && s.status==ovl::SunReadStatus::LayoutMismatch,"layout guard failure performs no object reads");
	m.Init(); s=m.Sample(true,reinterpret_cast<void*>(std::uintptr_t(0xdeadbeef)));
	Check(!s.valid,"unmapped Sky fails bounded reads");
	m.Init(); m.denied=reinterpret_cast<std::uintptr_t>(m.primary.data()); s=m.Sample();
	Check(!s.valid && !s.lightVerified,"unreadable primary vtable fails closed");
	m.Init(); m.Put(m.primary,0x30,2.f); s=m.Sample();
	Check(s.valid && !s.localRotationValid && s.worldRotationValid,"world orientation remains usable when local orientation fails");
	m.Put(m.primary,0x70,2.f); s=m.Sample();
	Check(!s.valid && s.status==ovl::SunReadStatus::InvalidDirection,"invalid world direction rejected even with malformed bases");
	m.Init(); m.denied=reinterpret_cast<std::uintptr_t>(m.primary.data()+0x30); s=m.Sample();
	Check(s.valid && !s.localRotationValid && s.worldRotationValid,"partial transform read has explicit validity");
	m.Init(); m.Put(m.primary,0x12C,std::numeric_limits<float>::quiet_NaN()); s=m.Sample();
	Check(!s.valid && !s.colorValid && s.status==ovl::SunReadStatus::InvalidColor,"nonfinite diffuse colour rejected");
	m.Init(); m.Put(m.primary,0x144,-1.f); s=m.Sample();
	Check(!s.valid,"negative dimmer rejected");
	m.Init(); m.Put(m.primary,0x144,9.f); s=m.Sample();
	Check(!s.valid,"out-of-bound dimmer rejected");
	m.Init(); m.Put(m.primary,0x144,0.f); s=m.Sample();
	Check(s.valid && s.colorValid,"zero nighttime light intensity accepted");
	m.Init(); m.denied=reinterpret_cast<std::uintptr_t>(m.primary.data()+0x12C); s=m.Sample();
	Check(!s.valid,"unreadable colour rejected");
	m.Init(); m.Put(m.primary,0x60,std::numeric_limits<float>::infinity()); s=m.Sample();
	Check(s.valid && !s.translateValid,"unusable optional position does not invalidate direction and colour");
	m.Init(); m.Put(m.primary,0x74,-1.f); m.Put(m.primary,0x70,0.f); m.Put(m.primary,0x80,1.f); m.Put(m.primary,0x84,0.f); s=m.Sample();
	Check(s.worldRotationValid && s.worldRotate[0][1]==-1.f && s.worldRotate[1][0]==1.f,"non-identity world rotation preserves row stride and sign");
	m.Init();
	for(auto* buffer:{&m.primary}) for(auto offset:{0x30,0x70}) {
		m.Put(*buffer,offset,-.654f);m.Put(*buffer,offset+4,.569f);m.Put(*buffer,offset+8,-.499f);
	}
	s=m.Sample();
	Check(s.valid && s.directionValid && !s.localRotationValid && !s.worldRotationValid,
		"captured daytime direction accepted without inventing a complete basis");
	m.Put(m.primary,0x70,-.612f);m.Put(m.primary,0x74,.623f);m.Put(m.primary,0x78,-.487f);s=m.Sample();
	Check(s.valid && s.directionValid && !s.worldRotationValid,"captured nighttime direction accepted");
	m.Put(m.primary,0x70,0.f);m.Put(m.primary,0x74,0.f);m.Put(m.primary,0x78,0.f);s=m.Sample();
	Check(!s.valid && !s.directionValid,"zero world direction fails despite other available context");
	std::printf("sun reader: %d checks, %d failures\n",checks,failures); return failures ? 1 : 0;
}
