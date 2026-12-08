// Portable checks for the engine-lighting core: synthetic memory only.
//
// These exercise the exact templates production uses, with a fake READ that
// enforces bounds. They are not engine reads, GPU reads or gameplay evidence;
// they only prove that documented offsets, validation and mutants behave.
#include "../native/src/EngineLighting.h"
#include "../native/src/OutdoorSunFrame.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace
{
	int checks = 0, failures = 0;
	void Check(bool ok, const char* what)
	{
		++checks;
		if (!ok) { ++failures; std::printf("FAIL: %s\n", what); }
	}
	void CheckNear(float got, float want, float tolerance, const char* what)
	{
		const bool ok = std::isfinite(got) && std::isfinite(want) && std::abs(got - want) <= tolerance;
		++checks;
		if (!ok) { ++failures; std::printf("FAIL: %s (got %f want %f)\n", what, got, want); }
	}

	// Synthetic committed memory with hard bounds: any read outside a block,
	// or a read across two blocks, fails exactly like the native SafeRead guard.
	struct Memory
	{
		std::map<std::uintptr_t, std::vector<unsigned char>> blocks;
		std::uintptr_t next{ 0x10000000 };
		mutable unsigned reads{}, rejected{};

		std::uintptr_t Allocate(std::size_t size)
		{
			const auto address = next;
			next += (size + 0xfff) & ~std::size_t{ 0xfff };
			blocks[address] = std::vector<unsigned char>(size, 0);
			return address;
		}
		void Write(std::uintptr_t address, std::size_t offset, const void* data, std::size_t size)
		{
			auto it = blocks.find(address);
			if (it == blocks.end() || offset + size > it->second.size()) {
				++failures;
				std::printf("FAIL: fixture write out of block addr=%zx offset=%zx size=%zu block=%zu\n",
					static_cast<std::size_t>(address), offset, size,
					it == blocks.end() ? std::size_t{ 0 } : it->second.size());
				return;
			}
			std::memcpy(it->second.data() + offset, data, size);
		}
		template <class T>
		void Write(std::uintptr_t address, std::size_t offset, const T& value) { Write(address, offset, &value, sizeof(value)); }

		bool Read(const void* base, std::size_t offset, void* out, std::size_t size) const
		{
			++reads;
			const auto address = reinterpret_cast<std::uintptr_t>(base);
			if (offset > UINTPTR_MAX - address) { ++rejected; return false; }
			const auto start = address + offset;
			for (const auto& [block, bytes] : blocks) {
				if (start >= block && start + size <= block + bytes.size()) {
					std::memcpy(out, bytes.data() + (start - block), size);
					return true;
				}
			}
			++rejected;
			return false;
		}
	};

	struct Fixture
	{
		Memory memory;
		ovl::EngineLightTypes types{};
		std::uintptr_t state{}, camera{}, sky{}, sun{}, directional{}, scene{}, bsLight{}, niLight{};

		explicit Fixture(bool withSun = true, bool withLocals = true)
		{
			types = {};
			state = memory.Allocate(0x200);
			camera = memory.Allocate(0x1a0);
			sky = memory.Allocate(0x100);
			scene = memory.Allocate(0x300);
			sun = memory.Allocate(0x80);
			directional = memory.Allocate(0x200);
			bsLight = memory.Allocate(0x200);
			niLight = memory.Allocate(0x200);

			types.state = state; types.camera = camera; types.sky = sky; types.scene = scene;
			types.cameraVtable = 0xc0de0001;
			types.sunNode = 0xc0de0002;
			types.directional = 0xc0de0003;
			types.sceneNode = 0xc0de0004;
			types.bsLight = 0xc0de0005;
			types.source = 0xc0de0006;
			types.sourcePoint = 0xc0de0007;
			const std::uintptr_t cameraVtable = types.cameraVtable;
			memory.Write(camera, 0, cameraVtable);
			// Identity basis: forward +Y, up +Z, right +X (right-handed, det +1).
			const float identity[3][4]{ {0,1,0,0}, {0,0,1,0}, {1,0,0,0} };
			memory.Write(camera, 0x70, identity, sizeof(identity));
			const float eye[3]{ 0, 0, 0 };
			memory.Write(camera, 0xa0, eye, sizeof(eye));
			const float projection[4][4]{{1.2f,0,0,0},{0,0,2.1f,0},{0,1.01f,0,-1},{0,1,0,0}};
			memory.Write(camera,0x120,projection,sizeof(projection));

			// Directional ambient: 90-degree rows, scale 0.5, translation 0.1.
			float transform[16]{};
			transform[0] = 0; transform[1] = 1; transform[2] = 0;
			transform[4] = 0; transform[5] = 0; transform[6] = 1;
			transform[8] = 1; transform[9] = 0; transform[10] = 0;
			transform[12] = 0.1f; transform[13] = 0.2f; transform[14] = 0.3f;
			transform[15] = 0.5f;
			memory.Write(state, 0xc0, transform, sizeof(transform));

			const std::uintptr_t sunNode = types.sunNode, directionalVtable = types.directional;
			memory.Write(sky, 0x80, sun);
			memory.Write(sun, 0, sunNode);
			memory.Write(sun, 0x38, directional);
			memory.Write(directional, 0, directionalVtable);
			const float ray[3]{ 0.5f, 0.5f, -std::sqrt(0.5f) };
			memory.Write(directional, 0x170, ray, sizeof(ray));
			const float encoded[3]{ 0.5f, 0.4f, 0.3f };
			memory.Write(directional, 0x12c, encoded, sizeof(encoded));
			memory.Write(directional, 0x144, 2.0f);

			const std::uintptr_t sceneVtable = types.sceneNode, bsLightVtable = types.bsLight;
			memory.Write(scene, 0, sceneVtable);
			if (withSun) {
				// A single ordinary, unshadowed, unscoped point light at +X.
				const std::uintptr_t lightList = memory.Allocate(64);
				memory.Write(scene, 0x158, lightList);
				memory.Write(scene, 0x160, std::uint32_t{ 8 });
				memory.Write(scene, 0x168, std::uint32_t{ withLocals ? 1u : 0u });
				memory.Write(lightList, 0, bsLight);
				if (withLocals) {
					memory.Write(bsLight, 0, bsLightVtable);
					memory.Write(bsLight, 0x10, 0.8f);
					memory.Write(bsLight, 0x18, std::uint32_t{ 0 });
					memory.Write(bsLight, 0x100, std::uint32_t{ 0 });
					memory.Write(bsLight, 0x118, std::uint32_t{ 0 });
					memory.Write(bsLight, 0x173, static_cast<unsigned char>(0));
					memory.Write(bsLight, 0x178, static_cast<unsigned char>(1));
					memory.Write(bsLight, 0x180, std::uint32_t{ 2 });
					memory.Write(bsLight, 0xb8, niLight);
					memory.Write(niLight, 0, types.source);
					memory.Write(niLight, 0x108, std::uint32_t{ 0 });
					const float position[3]{ 100, 0, 0 };
					memory.Write(niLight, 0xa0, position, sizeof(position));
					const float colour[3]{ 0.6f, 0.5f, 0.4f };
					memory.Write(niLight, 0x12c, colour, sizeof(colour));
					memory.Write(niLight, 0x138, 300.0f);
					memory.Write(niLight, 0x144, 1.0f);
					const float falloff[3]{ 0.0f, 1.0f, 2.0f };
					memory.Write(niLight, 0x170, falloff, sizeof(falloff));
				}
			}
		}

		ovl::EnvironmentLightingSample Frame(std::uint32_t frame = 7) const
		{
			return ovl::ReadEnvironmentFrame([this](const void* b, std::size_t o, void* v, std::size_t n) { return memory.Read(b, o, v, n); }, types, frame, 100.0, true, true);
		}
		ovl::EnvironmentLightingSample WithLights(const ovl::EnvironmentLightingSample& base,
			const ovl::EnvironmentRoomContext& room={},bool boxLayoutVerified=false) const
		{
			auto sample = base;
			ovl::ReadEnvironmentLights([this](const void* b, std::size_t o, void* v, std::size_t n) { return memory.Read(b, o, v, n); }, reinterpret_cast<const void*>(scene), types, sample, room,boxLayoutVerified);
			return sample;
		}
	};
}

int main()
{
	using namespace ovl;

	// --- decode and falloff -------------------------------------------------
	CheckNear(DecodeEngineLight(0.5f, 1.0f), std::pow(0.5f, 2.2f), 1e-5f, "decode gamma");
	CheckNear(DecodeEngineLight(-0.5f, 2.0f), -2.0f * std::pow(0.5f, 2.2f), 1e-5f, "decode keeps sign");
	Check(DecodeEngineLight(std::nanf(""), 1.0f) == 0.0f, "decode rejects NaN");
	Check(DecodeEngineLight(1.0f, 1e6f) <= 4.0f, "decode bounded");
	CheckNear(EnvironmentFalloff(0.0f, 10.0f), 1.0f, 1e-6f, "falloff at centre");
	CheckNear(EnvironmentFalloff(10.0f, 10.0f), 0.0f, 1e-6f, "falloff at radius");
	Check(EnvironmentFalloff(5.0f, 10.0f) < EnvironmentFalloff(1.0f, 10.0f), "falloff monotone");
	Check(EnvironmentFalloff(5.0f, 0.0f) == 0.0f, "falloff rejects zero radius");
	Check(EnvironmentFalloff(5.0f, 10.0f, LightVector{ 0.5f, 0.0f, 1.0f }) <
			  EnvironmentFalloff(5.0f, 10.0f), "native constant term attenuates");

	// --- outdoor sun render-pass handoff ------------------------------------
	{
		OutdoorSunFrame key{42,1,2,3,{10,20,30},{{{1,0,0},{0,1,0},{0,0,1}}}};
		OutdoorSunLatch sun;
		Check(!sun.Take(key),"outdoor sun never consumes an unobserved draw");
		Check(sun.Begin(key),"outdoor sun accepts one source draw");
		sun.Publish();
		Check(sun.Take(key) && !sun.Take(key),"matching visibility can be consumed only once");
		Check(!sun.Begin(key),"a second source draw in the frame is not accepted");
		sun.Publish();Check(!sun.Take(key),"an ambiguous source cannot publish");
		auto mismatch=[&](auto mutate) {
			OutdoorSunLatch fresh;fresh.Begin(key);fresh.Publish();auto other=key;mutate(other);
			return !fresh.Take(other) && !fresh.Take(key);
		};
		Check(mismatch([](auto& k){++k.frame;}),"outdoor sun rejects stale engine frames");
		Check(mismatch([](auto& k){++k.scene;}),"outdoor sun rejects a world-scene transition");
		Check(mismatch([](auto& k){++k.camera;}),"outdoor sun rejects another camera at the same pose");
		Check(mismatch([](auto& k){++k.sun;}),"outdoor sun rejects another light source");
		Check(mismatch([](auto& k){++k.eye[0];}),"outdoor sun rejects a changed eye position");
		Check(mismatch([](auto& k){k.rows[0]={0,1,0};}),"outdoor sun rejects a changed view direction");
		Check(sun.Begin(OutdoorSunFrame{43,key.scene,key.camera,key.sun,key.eye,key.rows}),"new frame can recover after a rejection");
		sun.Discard();Check(!sun.Take(key),"reset/discard leaves no consumable visibility");
		float m[4][4]{{.01f,0,0,0},{0,.01f,0,0},{0,0,.01f,0},{.25f,.2f,.1f,1.f}};
		LightVector uvz{};
		Check(ProjectOutdoorSunAnchor(key,m,uvz),"world eye is projected into the near cascade");
		CheckNear(uvz[0],.47f,1e-6f,"near anchor uses twelve units along camera forward");
		OutdoorSunProbes probes{};
		Check(ProjectOutdoorSunProbes(key,m,probes) && probes[0]==uvz,"three taps retain the scalar center");
		CheckNear(probes[1][2],.29f,1e-6f,"left probe follows negative camera right");
		CheckNear(probes[2][2],.51f,1e-6f,"right probe follows positive camera right");
		auto turned=key;turned.rows={{{1,0,0},{0,-1,0},{0,0,-1}}};
		OutdoorSunProbes reversed{};
		Check(ProjectOutdoorSunProbes(turned,m,reversed) && reversed[1]==probes[2] && reversed[2]==probes[1],
			"side ordering follows view, not atlas coordinates");
		m[3][2]=.66f;
		Check(ProjectOutdoorSunProbes(key,m,probes) && probes[1]==probes[0] && probes[2]==probes[0],
			"one out-of-bounds side collapses the entire span to center");
		m[3][2]=.1f;m[3][0]=1.f;
		Check(!ProjectOutdoorSunAnchor(key,m,uvz),"out-of-cascade coordinate is rejected, not clamped");
		m[3][0]=.25f;m[3][3]=.5f;
		Check(!ProjectOutdoorSunAnchor(key,m,uvz),"unexpected projective matrix is rejected");
		m[3][3]=1.f;m[1][1]=std::nanf("");
		Check(!ProjectOutdoorSunAnchor(key,m,uvz),"non-finite shadow coordinate is rejected");
	}

	// --- full frame ---------------------------------------------------------
	Fixture fixture;
	fixture.memory.Write(fixture.state,0,fixture.scene);
	EngineLightTypes bound{};
	Check(BindEnvironmentState([&](const void* b,std::size_t o,void* v,std::size_t n){return fixture.memory.Read(b,o,v,n);},fixture.state,bound) &&
		bound.state==fixture.state && bound.scene==fixture.scene,"State relocation is direct; only scene first field is dereferenced");
	auto frame = fixture.Frame();
	Check(frame.valid, "frame valid");
	Check(frame.camera.valid && frame.camera.outdoors, "camera valid and outdoors");
	Check(frame.projection.valid && frame.projection.scale[0]==1.2f && frame.projection.scale[1]==2.1f,
		"optional direction-only world projection captured");
	{
		Fixture unsupported;
		const float invalid=std::numeric_limits<float>::quiet_NaN();unsupported.memory.Write(unsupported.camera,0x120,invalid);
		const auto result=unsupported.Frame();Check(result.valid && !result.projection.valid,"bad projection disables reflection, not engine lighting");
		unsupported.memory.blocks[unsupported.camera].resize(0x100);
		const auto shortCamera=unsupported.Frame();Check(shortCamera.valid && !shortCamera.projection.valid,"unreadable projection retains safe lighting capture");
	}
	Check(frame.sunValid && frame.sunIdentity && frame.cameraIdentity==fixture.camera,"sun read with matching camera and light identities");
	CheckNear(frame.sunColor[0], DecodeEngineLight(0.5f, 2.0f), 1e-6f, "sun colour decoded with dimmer");
	// Column c of the rotation, times scale, plus that channel's translation.
	CheckNear(frame.ambient[0][2], 0.5f, 1e-6f, "ambient row0 z scaled");
	CheckNear(frame.ambient[0][3], 0.1f, 1e-6f, "ambient row0 translation");
	CheckNear(frame.ambient[1][0], 0.5f, 1e-6f, "ambient row1 x scaled");
	CheckNear(frame.ambient[1][3], 0.2f, 1e-6f, "ambient row1 translation");
	CheckNear(frame.ambient[2][1], 0.5f, 1e-6f, "ambient row2 y scaled");
	CheckNear(frame.ambient[2][3], 0.3f, 1e-6f, "ambient row2 translation");

	auto withLights = fixture.WithLights(frame);
	Check(withLights.localsValid, "locals read");
	Check(withLights.lightCount == 1, "one eligible local light");
	Check(withLights.rejected == 0, "no rejected light");
	Check(withLights.scanned == 1, "scanned count");
	Check(withLights.eligible == 1 && withLights.lights[0].diagnosticID != 0, "eligible count and opaque identity");
	CheckNear(withLights.lights[0].position[0], 100.0f, 1e-4f, "light position");

	ShaderEnvironmentConstants constants{};
	Check(BuildEnvironmentConstants(withLights, 100.05, withLights.frame, 0.55f, false, constants),
		"constants built");
	CheckNear(constants.control[0], 1.0f, 0.0f, "control enabled");
	CheckNear(constants.control[1], 1.0f, 0.0f, "control light count");
	CheckNear(constants.control[2], 1.0f, 0.0f, "control sun present");
	CheckNear(constants.control[3], 0.0f, 0.0f, "specular not from a single-channel map");
	CheckNear(constants.ambientGain[0], 0.55f, 1e-6f, "ambient gain bounded");
	// Travel ray is (+0.707,0,-0.707) after normalisation; toward-light negates it.
	// Camera rows are forward/up/right; the cached ray is travel, so the
	// toward-light vector negates it before the view mapping.
	CheckNear(constants.sunDirection[0], -0.5f, 1e-5f, "sun view x is toward the light");
	CheckNear(constants.sunDirection[1], 0.70710678f, 1e-5f, "sun view y is camera up");
	CheckNear(constants.sunDirection[2], 0.5f, 1e-5f, "sun view z is toward the viewer");
	CheckNear(constants.lightPosition[0][0], 100.0f, 1e-3f, "local light view x");
	CheckNear(constants.lightPosition[0][3], 300.0f, 1e-3f, "local light radius");
	CheckNear(constants.lightFalloff[0][2], 2.0f, 0.0f, "local falloff exponent");

	ShaderEnvironmentConstants authored{};
	Check(BuildEnvironmentConstants(withLights, 100.05, withLights.frame, 0.55f, true, authored),
		"constants built with authored specular");
	CheckNear(authored.control[3], 1.0f, 0.0f, "specular from multi-channel map");

	// --- direction mutants --------------------------------------------------
	{
		Fixture flipped;
		const float ray[3]{ -0.5f, -0.5f, std::sqrt(0.5f) };
		flipped.memory.Write(flipped.directional, 0x170, ray, sizeof(ray));
		auto mutant = flipped.Frame();
		ShaderEnvironmentConstants out{};
		Check(mutant.sunValid && BuildEnvironmentConstants(mutant, 100.05, mutant.frame, 0.5f, false, out),
			"flipped ray still reads");
		CheckNear(out.sunDirection[0], 0.5f, 1e-5f, "flipped ray reverses toward-light x");
		CheckNear(out.sunDirection[1], -0.70710678f, 1e-5f, "flipped ray reverses toward-light y");
	}
	{
		// Camera basis mutant: swap up/right, so the determinant flips to -1.
		Fixture swapped;
		const float bad[3][4]{ {0,1,0,0}, {1,0,0,0}, {0,0,1,0} };
		swapped.memory.Write(swapped.camera, 0x70, bad, sizeof(bad));
		auto mutant = swapped.Frame();
		Check(!mutant.valid, "mirrored camera basis rejected");
		Check(std::string(mutant.status) == "camera-unavailable", "mirrored camera status");
	}
	{
		// Frozen key: same frame but a stale timestamp must not be accepted.
		Fixture stale;
		auto mutant = stale.Frame();
		ShaderEnvironmentConstants out{};
		Check(!BuildEnvironmentConstants(mutant, 100.30, mutant.frame, 0.5f, false, out),
			"stale sample rejected");
		CheckNear(out.control[0], 0.0f, 0.0f, "stale sample leaves environment disabled");
		Check(!BuildEnvironmentConstants(mutant, 100.05, mutant.frame + 1, 0.5f, false, out),
			"frame mismatch rejected");
	}

	// --- ambient layout mutants --------------------------------------------
	{
		Fixture sheared;
		float transform[16]{};
		transform[0] = 1; transform[1] = 1; transform[2] = 0;
		transform[4] = 0; transform[5] = 0; transform[6] = 1;
		transform[8] = 1; transform[9] = 0; transform[10] = 0;
		transform[15] = 1;
		sheared.memory.Write(sheared.state, 0xc0, transform, sizeof(transform));
		auto mutant = sheared.Frame();
		Check(mutant.valid, "non-orthogonal RGB ambient planes are valid, not a geometric rotation");
		Check(mutant.ambient[1][0]==1.f, "correlated ambient coefficients are preserved");
	}
	{
		Fixture nanRows;
		float transform[16]{};
		transform[0] = std::nanf("");
		transform[5] = 1; transform[10] = 1; transform[15] = 1;
		nanRows.memory.Write(nanRows.state, 0xc0, transform, sizeof(transform));
		Check(!nanRows.Frame().valid, "NaN ambient rejected");
	}
	{
		Fixture zeroScale;
		float transform[16]{};
		transform[0] = 1; transform[5] = 1; transform[10] = 1; transform[15] = 0;
		zeroScale.memory.Write(zeroScale.state, 0xc0, transform, sizeof(transform));
		Check(zeroScale.Frame().valid, "zero directional ambient is a valid dark input");
	}

	// --- sun mutants --------------------------------------------------------
	{
		Fixture badVtable;
		badVtable.memory.Write(badVtable.directional, 0, std::uintptr_t{ 0xdead });
		auto mutant = badVtable.Frame();
		Check(mutant.valid && !mutant.sunValid, "wrong sun vtable yields ambient only");
		Check(std::string(mutant.status) == "ambient", "ambient-only status");
	}
	{
		Fixture shortRay;
		const float ray[3]{ 0.5f, 0.5f, 0.0f };
		shortRay.memory.Write(shortRay.directional, 0x170, ray, sizeof(ray));
		Check(!shortRay.Frame().sunValid, "non-unit sun ray rejected");
	}
	{
		Fixture hugeDimmer;
		hugeDimmer.memory.Write(hugeDimmer.directional, 0x144, 64.0f);
		Check(!hugeDimmer.Frame().sunValid, "out-of-range dimmer rejected");
	}

	// --- local light mutants ------------------------------------------------
	struct LightCase
	{
		const char* name;
		std::uint32_t offset;
		std::uint32_t value;
		bool byte;
		std::uint32_t block; // 0 scene, 1 bsLight, 2 niLight
	};
	{
		Fixture f;
		auto& m=f.memory;
		const auto culler=m.Allocate(0x160), entry=m.Allocate(0x148), graph=m.Allocate(0xc8),
			room=m.Allocate(8), other=m.Allocate(8), list=m.Allocate(16);
		constexpr std::uintptr_t entryVt=41, graphVt=42, roomVt=43;
		m.Write(culler,0x18,f.camera);m.Write(culler,0x150,entry);m.Write(f.scene,0x238,graph);
		m.Write(entry,0,entryVt);m.Write(entry,0x10,graph);m.Write(entry,0x30,room);
		m.Write(entry,0x140,12u);m.Write(graph,0,graphVt);m.Write(graph,0xc0,12u);m.Write(room,0,roomVt);
		const auto read=[&](const void* p,std::size_t o,void* out,std::size_t n){return m.Read(p,o,out,n);};
		const auto context=[&]{return ReadEnvironmentRoom(read,reinterpret_cast<const void*>(culler),
			f.scene,f.camera,70,entryVt,graphVt,roomVt);};
		const auto selection=context();
		Check(selection.room==room && selection.graph==graph,"stock cull root and graph resolved");
		m.Write(culler,0x18,other);Check(!context().room,"secondary camera excluded");m.Write(culler,0x18,f.camera);
		m.Write(entry,0x140,13u);Check(!context().room,"stale portal graph generation excluded");m.Write(entry,0x140,12u);
		m.Write(f.scene,0x238,other);Check(!context().room,"previous graph excluded even with matching world ID");
		m.Write(f.scene,0x238,graph);
		m.Write(entry,0x30,std::uintptr_t{});Check(!context().room,"missing root does not imply a room");
		m.Write(entry,0x30,room);

		auto base=f.Frame();base.camera.outdoors=false;base.engineFrame=70;base.sceneIdentity=f.scene;
		const auto light=f.bsLight;
		m.Write(light,0x138,graph);m.Write(light,0xf0,list);m.Write(light,0xf8,2u);
		m.Write(light,0x100,2u);m.Write(light,0x118,1u);m.Write(light,0x173,static_cast<unsigned char>(1));
		m.Write(list,0,other);m.Write(list,8,room);
		Check(f.WithLights(base).lightCount==0,"default leaves scoped lighting off");
		Check(f.WithLights(base,selection).lightCount==1,"same-frame explicit room match reaches point-light selector");
		auto stale=selection;--stale.engineFrame;
		Check(f.WithLights(base,stale).lightCount==0,"prior frame room excluded");
		stale=selection;stale.scene=other;
		Check(f.WithLights(base,stale).lightCount==0,"prior scene room excluded");
		stale=selection;stale.camera=other;
		Check(f.WithLights(base,stale).lightCount==0,"other camera room excluded");
		m.Write(light,0x138,other);Check(f.WithLights(base,selection).lightCount==0,"other light graph excluded");
		m.Write(light,0x138,graph);
		m.Write(light,0xf8,1u);Check(f.WithLights(base,selection).lightCount==0,"malformed room count excluded");
		m.Write(light,0xf8,2u);
		m.Write(list,8,other);Check(f.WithLights(base,selection).lightCount==0,"nearby other-room lamp excluded");
		m.Write(light,0x100,0u);Check(f.WithLights(base,selection).lightCount==0,"portal-only light excluded");

		// Rotated asymmetric shape: the short box axis is in world Y, not world X.
		m.Write(list,8,room);m.Write(light,0x100,2u);m.Write(light,0x180,5u);
		m.Write(light,0x60,LightVector{0,1,0});m.Write(light,0x70,LightVector{-1,0,0});
		m.Write(light,0x80,LightVector{0,0,1});m.Write(light,0xa0,LightVector{0,0,0});
		m.Write(light,0xac,LightVector{10,80,40});base.eye={40,0,0};
		const auto box=f.WithLights(base,selection,true);
		Check(box.lightCount==1 && box.lights[0].eyeWeightedBox && box.lights[0].roomScoped &&
			box.lights[0].color[0]>0 && box.lights[0].specular==1,"same-room box preserves source specular flag");
		m.Write(light,0x178,static_cast<unsigned char>(0));
		Check(f.WithLights(base,selection,true).lights[0].specular==0,"diffuse-only box stays diffuse-only");
		m.Write(light,0x178,static_cast<unsigned char>(1));
		m.Write(f.niLight,0x12c,LightVector{2,1,.5f});m.Write(f.niLight,0x144,2.f);
		const auto brightBox=f.WithLights(base,selection,true);
		m.Write(f.niLight,0x144,4.f);
		const auto brighterBox=f.WithLights(base,selection,true);
		Check(brightBox.lightCount==1 && brighterBox.lightCount==1 && brightBox.lights[0].color[0]>4.f,
			"bright box does not inherit legacy point clamp");
		CheckNear(brighterBox.lights[0].color[0],2.f*brightBox.lights[0].color[0],1e-5f,
			"doubling bright box dimmer doubles weighted input");
		ShaderEnvironmentConstants packedBox{};
		Check(BuildEnvironmentConstants(brighterBox,100.05,brighterBox.frame,1.f,false,packedBox) &&
			packedBox.lightFalloff[0][3]==1.f && packedBox.lightColor[0][0]==brighterBox.lights[0].color[0],
			"shader receives unclamped box strength and box lane flag");
		auto malformedBox=brighterBox;malformedBox.lights[0].color[0]=kEnvironmentBoxInputBound+1.f;
		Check(!BuildEnvironmentConstants(malformedBox,100.05,malformedBox.frame,1.f,false,packedBox),
			"malformed box colour is rejected, not clamped");
		Check(f.WithLights(base,selection).lightCount==0 && f.WithLights(base,{},true).lightCount==0,
			"box requires verified layout and current room");
		base.eye={0,11,0};Check(f.WithLights(base,selection,true).lightCount==0,"outside rotated box but inside radius excluded");
		base.eye={40,9.5f,0};
		CheckNear(EnvironmentBoxEyeWeight(read,reinterpret_cast<const void*>(light),base.eye),.5f,1e-5f,"inward edge fade");
		m.Write(light,0x70,LightVector{0,1,0});
		Check(f.WithLights(base,selection,true).lightCount==0,"malformed box frame excluded");
	}
	const LightCase cases[]{
		{ "cone shape excluded", 0x180, 6, false, 1 },
		{ "box shape excluded", 0x180, 5, false, 1 },
		{ "culled light excluded", 0x18, 255, false, 1 },
		{ "portal-strict excluded", 0x173, 1, true, 1 },
		{ "room-restricted excluded", 0x100, 1, false, 1 },
		{ "portal-restricted excluded", 0x118, 1, false, 1 },
		{ "app-culled source excluded", 0x108, 1, false, 2 },
	};
	for (const auto& test : cases) {
		Fixture mutant;
		const auto block = test.block == 1 ? mutant.bsLight : mutant.niLight;
		if (test.byte) mutant.memory.Write(block, test.offset, static_cast<unsigned char>(test.value));
		else mutant.memory.Write(block, test.offset, test.value);
		auto sample = mutant.WithLights(mutant.Frame());
		Check(sample.lightCount == 0 && sample.rejected >= 1, test.name);
		const unsigned reason=test.offset==0x180 ? 1 : test.offset==0x18 ? 2 : test.offset==0x108 ? 4 : 3;
		Check(sample.lightRejected[reason]==1, "exclusion reason logged without relaxing policy");
	}
	{
		Fixture mutant;
		mutant.memory.Write(mutant.niLight, 0x138, 0.0f);
		Check(mutant.WithLights(mutant.Frame()).lightCount == 0, "zero radius excluded");
	}
	{
		Fixture mutant;
		mutant.memory.Write(mutant.niLight, 0x144, std::nanf(""));
		Check(mutant.WithLights(mutant.Frame()).lightCount == 0, "NaN dimmer excluded");
	}
	{
		Fixture mutant;
		mutant.memory.Write(mutant.niLight, 0xa0, std::nanf(""));
		Check(mutant.WithLights(mutant.Frame()).lightCount == 0, "NaN position excluded");
	}
	{
		// The list claims more entries than its capacity: reject the whole list.
		Fixture mutant;
		mutant.memory.Write(mutant.scene, 0x168, std::uint32_t{ 4096 });
		auto sample = mutant.WithLights(mutant.Frame());
		Check(!sample.localsValid && sample.lightCount == 0, "over-capacity list rejected");
	}
	{
		// Wrong list-entry vtable: rejected, not dereferenced further.
		Fixture mutant;
		mutant.memory.Write(mutant.bsLight, 0, std::uintptr_t{ 0xbeef });
		Check(mutant.WithLights(mutant.Frame()).lightCount == 0, "wrong BSLight vtable rejected");
	}
	{
		Fixture mutant;
		mutant.memory.Write(mutant.niLight, 0, std::uintptr_t{ 0xbeef });
		Check(mutant.WithLights(mutant.Frame()).lightCount == 0, "wrong source vtable rejected");
	}
	{
		Fixture mutant;
		mutant.memory.Write(mutant.scene, 0, std::uintptr_t{ 0xbeef });
		auto sample = mutant.WithLights(mutant.Frame());
		Check(!sample.localsValid, "wrong ShadowSceneNode vtable rejected");
	}

	// --- ranking and bounds -------------------------------------------------
	{
		Fixture ranked;
		const std::uintptr_t list = ranked.memory.Allocate(8 * 8);
		ranked.memory.Write(ranked.scene, 0x158, list);
		ranked.memory.Write(ranked.scene, 0x160, std::uint32_t{ 8 });
		ranked.memory.Write(ranked.scene, 0x168, std::uint32_t{ 6 });
		for (unsigned i = 0; i < 6; ++i) {
			const auto entry = ranked.memory.Allocate(0x200);
			ranked.memory.Write(entry, 0, ranked.types.bsLight);
			ranked.memory.Write(entry, 0x10, 1.0f);
			ranked.memory.Write(entry, 0x180, std::uint32_t{ 2 });
			ranked.memory.Write(entry, 0x178, static_cast<unsigned char>(1));
			const auto source = ranked.memory.Allocate(0x200);
			ranked.memory.Write(entry, 0xb8, source);
			ranked.memory.Write(source, 0, ranked.types.source);
			const float position[3]{ static_cast<float>(i * 10), 0, 0 };
			ranked.memory.Write(source, 0xa0, position, sizeof(position));
			const float colour[3]{ 0.1f * static_cast<float>(i + 1), 0, 0 };
			ranked.memory.Write(source, 0x12c, colour, sizeof(colour));
			ranked.memory.Write(source, 0x138, 400.0f);
			ranked.memory.Write(source, 0x144, 1.0f);
			ranked.memory.Write(list, i * 8, entry);
		}
		auto sample = ranked.WithLights(ranked.Frame());
		Check(sample.lightCount == 4, "at most four lights retained");
		Check(sample.scanned == 6, "all entries scanned");
		Check(sample.eligible == 6 && sample.eligible-sample.lightCount==2, "eligible but omitted by four-light budget");
		bool strongestKept = false, weakestDropped = true;
		for (unsigned i = 0; i < sample.lightCount; ++i) {
			if (std::abs(sample.lights[i].position[0] - 50.0f) < 1e-3f) strongestKept = true;
			if (std::abs(sample.lights[i].position[0] - 0.0f) < 1e-3f) weakestDropped = false;
		}
		Check(strongestKept, "brightest light retained");
		Check(weakestDropped, "weakest light dropped");
	}

	// --- missing pieces fail closed ----------------------------------------
	{
		Fixture missing(true, false);
		ovl::EngineLightTypes empty{};
		auto sample = ReadEnvironmentFrame([&](const void* b, std::size_t o, void* v, std::size_t n) { return missing.memory.Read(b, o, v, n); }, empty, 1, 100.0, true, true);
		Check(!sample.valid && std::string(sample.status) == "layout-mismatch", "no state/camera fails closed");
		auto unverified = ReadEnvironmentFrame([&](const void* b, std::size_t o, void* v, std::size_t n) { return missing.memory.Read(b, o, v, n); }, missing.types, 1, 100.0, true, false);
		Check(!unverified.valid, "unverified layout fails closed");
	}
	{
		Fixture noSky;
		noSky.memory.Write(noSky.sky, 0x80, std::uintptr_t{ 0 });
		auto sample = noSky.Frame();
		Check(sample.valid && !sample.sunValid, "missing sun keeps ambient");
	}
	{
		Fixture noEye;
		noEye.memory.Write(noEye.camera, 0xa0, std::nanf(""));
		Check(!noEye.Frame().valid, "invalid eye fails closed");
	}
	{
		Fixture noScene;
		noScene.types.scene = 0;
		auto sample = noScene.Frame();
		Check(sample.valid && !sample.localsValid && sample.lightCount == 0, "no scene keeps ambient/sun");
	}

	// --- constants bounds ---------------------------------------------------
	{
		ShaderEnvironmentConstants out{};
		EnvironmentLightingSample zero{};
		Check(!BuildEnvironmentConstants(zero, 100.0, 0, 0.5f, false, out), "empty sample rejected");
		CheckNear(out.control[0], 0.0f, 0.0f, "empty sample writes disabled control");
		auto oversized = withLights;
		oversized.lightCount = 9;
		Check(!BuildEnvironmentConstants(oversized, 100.05, oversized.frame, 0.5f, false, out), "too many lights rejected");
		auto badGain = withLights;
		Check(BuildEnvironmentConstants(badGain, 100.05, badGain.frame, 9.0f, false, out), "huge gain still builds");
		CheckNear(out.ambientGain[0], 1.5f, 1e-6f, "ambient gain clamped");
		auto badColour = withLights;
		badColour.sunColor[1] = 99.0f;
		Check(!BuildEnvironmentConstants(badColour, 100.05, badColour.frame, 0.5f, false, out), "out-of-range sun colour rejected");
	}

	// --- basis mapping ------------------------------------------------------
	{
		LightCameraSample camera{};
		camera.valid = true;
		camera.rows[2][0] = 1; camera.rows[1][1] = 1; camera.rows[0][2] = 1; // right,up,forward
		const LightVector mapped = ToLightView(camera, LightVector{ 0, 0, -1 });
		CheckNear(mapped[0], 0.0f, 1e-6f, "toward-viewer maps to +z under identity");
	}

	std::printf("%s: %d checks, %d failure(s)\n", failures ? "FAIL" : "PASS", checks, failures);
	return failures ? 1 : 0;
}
