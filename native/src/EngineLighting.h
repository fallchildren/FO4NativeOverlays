#pragma once
#include "DirectionalLighting.h"
#include "MaterialLighting.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace ovl {
// Engine-derived lighting inputs for the visor material response.
//
// Everything here is a CPU snapshot. No borrowed engine pointer survives a
// call and nothing here renders, allocates on the render thread, or calls an
// engine setter. The template readers are shared by production and by
// synthetic-memory fixtures so fault handling is testable off-target.

inline constexpr unsigned kEnvironmentLights=4;
inline constexpr float kEnvironmentAmbientDecode=2.2f;
// Validated box inputs are at most 16^2.2 * 8 < 4096 before attenuation.
// This is a reject-only packing guard, not a brightness clamp.
inline constexpr float kEnvironmentBoxInputBound=4096.f;

struct EnvironmentPointLight {
	LightVector position{}, color{}, falloff{0,1,2}; // world pos; linear rgb; x=constant,y=scalar,z=exponent
	float radius{}, specular{};
	std::uint64_t diagnosticID{}; // opaque candidate identity; never dereferenced
	bool roomScoped{}, eyeWeightedBox{}; // box RGB already includes eye-space range and volume weights
};

struct EnvironmentLightingSample {
	LightCameraSample camera;
	MaterialProjection projection; // optional; invalid disables scene reflection only
	LightVector eye{}, sunRay{}, sunColor{};
	// Channel c is pow(max(0, dot(row[c].xyz, Nworld) + row[c].w), 2.2).
	float ambient[3][4]{};
	std::array<EnvironmentPointLight,kEnvironmentLights> lights{};
	std::uint32_t frame{}, engineFrame{}, lightCount{}, scanned{}, rejected{}, eligible{};
	std::uintptr_t sceneIdentity{}, cameraIdentity{}, sunIdentity{}; // frame-local; never dereferenced by the compositor
	// Invalid data, shape, inactive, room/portal/strict scope, source flags,
	// negligible influence. Counts cover this candidate list, not all lights.
	std::array<std::uint32_t,6> lightRejected{};
	std::uint32_t validationReads{},validationQueries{},validationHits{};
	double timestamp{};
	bool valid{}, sunValid{}, localsValid{}, roomContextUsed{};
	const char* status{"unavailable"};
	bool Fresh(double now,std::uint32_t currentFrame) const {
		const double age=now-timestamp;
		return valid && frame==currentFrame && std::isfinite(age) && age>=0 && age<=.25;
	}
};

// Separate PS b1 buffer. Quad b0 keeps its 272-byte ABI, so the accepted
// shader path cannot be perturbed by a size mismatch in these constants.
struct ShaderEnvironmentConstants {
	float ambient[3][4]{};
	float viewToWorld[3][4]{};  // right, up, toward viewer (camera rows 2/1/-0)
	float sunDirection[4]{}, sunColor[4]{}; // sunColor.w: matching GPU outdoor visibility is bound
	float lightPosition[kEnvironmentLights][4]{}; // view-space xyz, radius w
	float lightColor[kEnvironmentLights][4]{};    // linear rgb, specular weight w
	float lightFalloff[kEnvironmentLights][4]{};  // native xyz; w indicates box RGB is already weighted at the eye
	float control[4]{};                           // enabled, count, sun, specular-from-G
	float ambientGain[4]{};                       // bounded additive ambient scale
};
static_assert(sizeof(ShaderEnvironmentConstants)==352);
static_assert(offsetof(ShaderEnvironmentConstants,control)==320);
static_assert(offsetof(ShaderEnvironmentConstants,ambientGain)==336);

inline bool EngineLightingRequested(std::string_view text) {
	// Exact, bounded developer opt-in; separate from the sun-only PoC file.
	return text=="engine" || text=="engine\n" || text=="engine\r\n";
}

// Engine colours are gamma-encoded legacy values scaled by the light's dimmer.
// Not native HDR radiance: decode, scale and bound explicitly.
inline float DecodeEngineLight(float encoded,float scale) noexcept {
	if(!std::isfinite(encoded) || !std::isfinite(scale))return 0;
	const float decoded=std::copysign(std::pow(std::abs(encoded),kEnvironmentAmbientDecode),encoded)*scale;
	return std::isfinite(decoded) ? std::clamp(decoded,-4.f,4.f) : 0;
}

inline LightVector ToLightView(const LightCameraSample& camera,const LightVector& vector) noexcept {
	LightVector result{};
	for(int c=0;c<3;++c) {
		result[0]+=camera.rows[2][c]*vector[c];
		result[1]+=camera.rows[1][c]*vector[c];
		result[2]-=camera.rows[0][c]*vector[c];
	}
	return result;
}

// Native point-light attenuation: 1 - clamp(a + b * x^c), then the squared
// engine-style falloff. Coefficients come from the light, never assumed.
inline float EnvironmentFalloff(float distance,float radius,const LightVector& terms={0,1,2}) noexcept {
	if(!std::isfinite(distance) || !std::isfinite(radius) || radius<=0)return 0;
	const float x=std::clamp(distance/radius,0.f,1.f);
	const float shaped=std::clamp(terms[0]+terms[1]*std::pow(x,std::max(terms[2],0.f)),0.f,1.f);
	const float falloff=std::pow(1.f-shaped,2.2f);
	return std::isfinite(falloff) ? falloff : 0;
}

// These are RGB response planes packed in a NiTransform, NOT a geometric
// rotation. Coloured/constant ambient may have correlated or zero axes. Layout
// identity must be established separately; orthogonality is not a valid guard.
inline bool AmbientRowsValid(const float (&rows)[3][4]) noexcept {
	return FiniteRange(rows[0],12,-8,8);
}

inline bool BuildEnvironmentConstants(const EnvironmentLightingSample& sample,double now,
	std::uint32_t frame,float ambientGain,bool specularChannelAuthored,
	ShaderEnvironmentConstants& out) noexcept {
	out={};
	if(!sample.Fresh(now,frame) || !CameraLightBasisValid(sample.camera.rows) ||
		!FiniteRange(sample.eye.data(),3,-1e7f,1e7f) || sample.lightCount>kEnvironmentLights ||
		!AmbientRowsValid(sample.ambient))return false;
	for(int c=0;c<3;++c) {
		for(int j=0;j<4;++j)out.ambient[c][j]=sample.ambient[c][j];
		out.viewToWorld[0][c]=sample.camera.rows[2][c];
		out.viewToWorld[1][c]=sample.camera.rows[1][c];
		out.viewToWorld[2][c]=-sample.camera.rows[0][c];
	}
	if(sample.sunValid && sample.camera.outdoors) {
		float ray[3]{}, view[3]{};
		if(!UnitLightVector(sample.sunRay.data(),ray) || !FiniteRange(sample.sunColor.data(),3,0,4))return false;
		// Cached light direction is a travel ray; the shader needs toward-light.
		const LightVector toward=ToLightView(sample.camera,LightVector{-ray[0],-ray[1],-ray[2]});
		if(!UnitLightVector(toward.data(),view))return false;
		for(int c=0;c<3;++c) {out.sunDirection[c]=view[c];out.sunColor[c]=sample.sunColor[c];}
		out.control[2]=1;
	}
	if(sample.localsValid) {
		for(unsigned i=0;i<sample.lightCount;++i) {
			const auto& light=sample.lights[i];
			if(!FiniteRange(light.position.data(),3,-1e7f,1e7f) ||
				!(light.eyeWeightedBox ? FiniteRange(light.color.data(),3,0,kEnvironmentBoxInputBound) :
					FiniteRange(light.color.data(),3,-4,4)) ||
				!FiniteRange(light.falloff.data(),3,0,64) ||
				!std::isfinite(light.radius) || light.radius<=0 || light.radius>1e6 ||
				!std::isfinite(light.specular) || light.specular<0 || light.specular>1)return false;
			LightVector delta{};
			for(int c=0;c<3;++c)delta[c]=light.position[c]-sample.eye[c];
			delta=ToLightView(sample.camera,delta);
			for(int c=0;c<3;++c) {
				out.lightPosition[i][c]=delta[c];
				out.lightColor[i][c]=light.color[c];
				out.lightFalloff[i][c]=light.falloff[c];
			}
			out.lightPosition[i][3]=light.radius;
			out.lightColor[i][3]=light.specular;
			out.lightFalloff[i][3]=light.eyeWeightedBox ? 1.f : 0.f;
		}
	}
	out.control[0]=1;
	out.control[1]=sample.localsValid ? static_cast<float>(sample.lightCount) : 0.f;
	// Specular strength comes from material G only when the map actually
	// authored it; the installed BC4 roughness maps must keep weight 1.
	out.control[3]=specularChannelAuthored ? 1.f : 0.f;
	out.ambientGain[0]=std::isfinite(ambientGain) ? std::clamp(ambientGain,0.f,1.5f) : 0.f;
	return true;
}

struct EngineLightTypes {
	std::uintptr_t state{}, sky{}, camera{}, scene{};
	std::uintptr_t cameraVtable{}, sunNode{}, directional{}, sceneNode{}, bsLight{};
	std::uintptr_t source{}, sourcePoint{}; // NiLight and NiPointLight
};

// The relocation is the State object's address, not a pointer-to-State slot.
// Its first field is the world ShadowSceneNode pointer. Shared with native tests.
template<class Read>
bool BindEnvironmentState(Read&& read,std::uintptr_t stateAddress,EngineLightTypes& types) noexcept {
	types.state=stateAddress;types.scene=0;
	return stateAddress && read(reinterpret_cast<const void*>(stateAddress),0,&types.scene,sizeof(types.scene));
}

// Ambient: BSShaderManager::State + directional ambient NiTransform. The engine
// evaluates (N,1) against rows whose xyz carry rotation*scale and whose w is the
// translation, so we keep that form rather than pre-decoding to a plane.
template<class Read>
bool ReadEnvironmentAmbient(Read&& read,const void* state,float rows[3][4]) noexcept {
	float transform[16]{};
	if(!read(state,0xc0,transform,sizeof(transform)))return false;
	const float scale=transform[15];
	if(!std::isfinite(scale) || scale<0.f || scale>16)return false;
	float rotate[3][4]{},plain[3][4]{};
	for(int j=0;j<3;++j)for(int c=0;c<3;++c)rotate[j][c]=transform[j*4+c]*scale;
	for(int c=0;c<3;++c) {
		if(!std::isfinite(transform[12+c]) || std::abs(transform[12+c])>8)return false;
		for(int j=0;j<3;++j) {
			if(!std::isfinite(rotate[j][c]))return false;
			plain[c][j]=rotate[j][c];
		}
		plain[c][3]=transform[12+c];
	}
	if(!AmbientRowsValid(plain))return false;
	std::memcpy(rows,plain,sizeof(plain));
	return true;
}

// Sun: Sky node -> cached NiDirectionalLight. Direction is the engine's own
// cached travel ray (signed XOR in Sun::Update). Colour is decoded from the raw
// diffuse and scaled by dimmer only; no HDR scale is invented here.
template<class Read>
bool ReadEnvironmentSun(Read&& read,const void* sky,EngineLightTypes types,EnvironmentLightingSample& s) noexcept {
	std::uintptr_t sun{}, light{}, vt{};
	if(!read(sky,0x80,&sun,8) || !sun ||
		!read(reinterpret_cast<void*>(sun),0,&vt,8) || vt!=types.sunNode)return false;
	if(!read(reinterpret_cast<void*>(sun),0x38,&light,8) || !light)return false;
	if(!read(reinterpret_cast<void*>(light),0,&vt,8) || vt!=types.directional)return false;
	float ray[3]{}, encoded[3]{}, dimmer{};
	if(!read(reinterpret_cast<void*>(light),0x170,ray,12) || !UnitLightVector(ray,s.sunRay.data()))return false;
	if(!read(reinterpret_cast<void*>(light),0x12c,encoded,12) || !FiniteRange(encoded,3,0,16))return false;
	if(!read(reinterpret_cast<void*>(light),0x144,&dimmer,4) || !std::isfinite(dimmer) || dimmer<0 || dimmer>8)return false;
	for(int c=0;c<3;++c)s.sunColor[c]=DecodeEngineLight(encoded[c],dimmer);
	s.sunIdentity=light;
	s.sunValid=true;
	return true;
}

// Ordinary unshadowed, unscoped point lights only. Cone/box/hemisphere shapes,
// shadow lists, portal/room-restricted lights and faded-out or culled entries
// are skipped explicitly: they cannot be made correct by a distance term.
// Frame-local identities only: the native caller must obtain these from
// the stock main-camera cull, not from a visible-room list or a shadow view.
struct EnvironmentRoomContext {
	std::uintptr_t scene{}, camera{}, graph{}, room{};
	std::uint32_t engineFrame{};
};

template<class Read>
EnvironmentRoomContext ReadEnvironmentRoom(Read&& read,const void* culler,
	std::uintptr_t scene,std::uintptr_t mainCamera,std::uint32_t engineFrame,
	std::uintptr_t entryVtable,std::uintptr_t graphVtable,std::uintptr_t roomVtable) noexcept {
	if(!culler || !scene || !mainCamera || !entryVtable || !graphVtable || !roomVtable)return {};
	std::uintptr_t camera{}, entry{}, sceneGraph{}, graph{}, room{}, vt{};
	std::uint32_t entryWorld{}, graphWorld{};
	if(!read(culler,0x18,&camera,8) || camera!=mainCamera ||
		!read(culler,0x150,&entry,8) || !entry ||
		!read(reinterpret_cast<const void*>(scene),0x238,&sceneGraph,8) || !sceneGraph)return {};
	const auto* e=reinterpret_cast<const void*>(entry);
	if(!read(e,0,&vt,8) || vt!=entryVtable || !read(e,0x10,&graph,8) || graph!=sceneGraph ||
		!read(e,0x30,&room,8) || !room || !read(e,0x140,&entryWorld,4))return {};
	const auto* g=reinterpret_cast<const void*>(graph);
	if(!read(g,0,&vt,8) || vt!=graphVtable || !read(g,0xc0,&graphWorld,4) || graphWorld!=entryWorld ||
		!read(reinterpret_cast<const void*>(room),0,&vt,8) || vt!=roomVtable)return {};
	return {scene,camera,graph,room,engineFrame};
}

// Only call with stable room arrays; the runtime synchronization has to be
// established before supplying a context to the production scanner.
template<class Read>
bool EnvironmentLightListsRoom(Read&& read,const void* light,std::uint32_t rooms,
	const EnvironmentRoomContext& context) noexcept {
	if(!context.graph || !context.room || !rooms || rooms>256)return false;
	std::uint32_t capacity{};
	std::uintptr_t graph{}, data{};
	if(!read(light,0x138,&graph,8) || graph!=context.graph ||
		!read(light,0xf0,&data,8) || !data ||
		!read(light,0xf8,&capacity,4) || rooms>capacity)return false;
	// Read the entire bounded list: a partial/unreadable list is not proof.
	std::array<std::uintptr_t,256> entries;
	if(!read(reinterpret_cast<const void*>(data),0,entries.data(),rooms*sizeof(entries[0])))return false;
	for(std::uint32_t i=0;i<rooms;++i)if(entries[i]==context.room)return true;
	return false;
}

// Stock BSLight::GetLuminanceAtPoint (1.11.240 AL 2318428): rows at
// 0x60/70/80 transform eye minus box centre, then test signed half extents.
// Ramp only the inner 10% at a face; never expand the volume.
template<class Read>
float EnvironmentBoxEyeWeight(Read&& read,const void* light,const LightVector& eye) noexcept {
	LightVector center{}, half{}, axes[3]{};
	if(!FiniteRange(eye.data(),3,-1e7f,1e7f) ||
		!read(light,0xa0,center.data(),12) || !FiniteRange(center.data(),3,-1e7f,1e7f) ||
		!read(light,0xac,half.data(),12) || !FiniteRange(half.data(),3,0.01f,1e6f))return 0;
	const auto dot=[](const LightVector& a,const LightVector& b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];};
	const LightVector delta{eye[0]-center[0],eye[1]-center[1],eye[2]-center[2]};
	float edge=0;
	for(unsigned i=0;i<3;++i) {
		if(!read(light,0x60+i*0x10,axes[i].data(),12) || !FiniteRange(axes[i].data(),3,-1.01f,1.01f) ||
			std::abs(dot(axes[i],axes[i])-1.f)>0.01f)return 0;
		for(unsigned j=0;j<i;++j)if(std::abs(dot(axes[i],axes[j]))>0.01f)return 0;
		edge=std::max(edge,std::abs(dot(delta,axes[i]))/half[i]);
	}
	const float x=std::clamp((1.f-edge)*10.f,0.f,1.f);
	return x*x*(3.f-2.f*x);
}

template<class Read>
void ReadEnvironmentLights(Read&& read,const void* node,EngineLightTypes types,
	EnvironmentLightingSample& s, const EnvironmentRoomContext& room={},bool boxLayoutVerified=false) noexcept {
	std::uintptr_t data{};
	std::uint32_t capacity{}, count{};
	std::uintptr_t vt{};
	if(!read(node,0,&vt,8) || vt!=types.sceneNode)return;
	if(!read(node,0x158,&data,8) || !read(node,0x160,&capacity,4) || !read(node,0x168,&count,4))return;
	if(count>1024 || count>capacity || (count && !data))return;
	const bool roomCurrent=s.valid && s.camera.valid && !s.camera.outdoors && room.scene && room.camera && room.room && room.graph &&
		room.scene==reinterpret_cast<std::uintptr_t>(node) && room.scene==s.sceneIdentity &&
		room.camera==types.camera && room.engineFrame==s.engineFrame;
	s.roomContextUsed=roomCurrent;
	std::array<float,kEnvironmentLights> scores{};
	const auto reject=[&](unsigned reason){++s.rejected;++s.lightRejected[reason];};
	for(std::uint32_t i=0;i<count;++i) {
		++s.scanned;
		std::uintptr_t light{};
		if(!read(reinterpret_cast<void*>(data),i*8,&light,8) || !light) {reject(0);continue;}
		std::uintptr_t lightVt{};
		if(!read(reinterpret_cast<void*>(light),0,&lightVt,8) || lightVt!=types.bsLight) {reject(0);continue;}
		std::uint32_t shape{}, cull{};
		float fade{};
		std::uint32_t rooms{}, portals{};
		unsigned char strict{};
		if(!read(reinterpret_cast<void*>(light),0x180,&shape,4)) {reject(0);continue;}
		const bool box=shape==5 && boxLayoutVerified;
		if(shape!=2 && !box) {reject(1);continue;}
		if(!read(reinterpret_cast<void*>(light),0x18,&cull,4) ||
			!read(reinterpret_cast<void*>(light),0x10,&fade,4) || !std::isfinite(fade) || fade>1) {reject(0);continue;}
		if(cull==255 || fade<=0) {reject(2);continue;}
		if(!read(reinterpret_cast<void*>(light),0x100,&rooms,4) ||
			!read(reinterpret_cast<void*>(light),0x118,&portals,4) ||
			!read(reinterpret_cast<void*>(light),0x173,&strict,1)) {reject(0);continue;}
		const bool roomScoped=rooms || portals || strict;
		if((roomScoped || box) &&
			(!roomCurrent || !EnvironmentLightListsRoom(read,reinterpret_cast<const void*>(light),rooms,room))) {
			reject(3);continue;
		}
		unsigned char specular{};
		std::uintptr_t source{};
		if(!read(reinterpret_cast<void*>(light),0x178,&specular,1) || specular>1 ||
			!read(reinterpret_cast<void*>(light),0xb8,&source,8) || !source) {reject(0);continue;}
		std::uintptr_t sourceVt{};
		if(!read(reinterpret_cast<void*>(source),0,&sourceVt,8) ||
			(sourceVt!=types.source && sourceVt!=types.sourcePoint)) {reject(0);continue;}
		EnvironmentPointLight p{};p.diagnosticID=static_cast<std::uint64_t>(light);p.roomScoped=roomScoped;
		std::uint32_t flags{};
		float raw[3]{}, dimmer{};
		if(!read(reinterpret_cast<void*>(source),0x108,&flags,4)) {reject(0);continue;}
		if(flags&1) {reject(4);continue;}
		if(!read(reinterpret_cast<void*>(source),0xa0,p.position.data(),12) || !FiniteRange(p.position.data(),3,-1e7f,1e7f) ||
			!read(reinterpret_cast<void*>(source),0x12c,raw,12) || !FiniteRange(raw,3,-16,16) ||
			!read(reinterpret_cast<void*>(source),0x138,&p.radius,4) || !std::isfinite(p.radius) || p.radius<=0 || p.radius>1e6 ||
			!read(reinterpret_cast<void*>(source),0x144,&dimmer,4) || !std::isfinite(dimmer) || dimmer<0 || dimmer>8 ||
			!read(reinterpret_cast<void*>(source),0x170,p.falloff.data(),12) || !FiniteRange(p.falloff.data(),3,0,64)) {reject(0);continue;}
		float distance2=0,brightness=0;
		for(int c=0;c<3;++c) {
			const float delta=p.position[c]-s.eye[c];
			distance2+=delta*delta;
			// Boxes preserve positive decoded strength; only ordinary point
			// lanes use the legacy colour clamp. Inputs were range-checked above.
			p.color[c]=box ? std::pow(std::max(0.f,raw[c]),kEnvironmentAmbientDecode)*dimmer*fade :
				DecodeEngineLight(raw[c],dimmer*fade);
			brightness=std::max(brightness,std::abs(p.color[c]));
		}
		p.specular=static_cast<float>(specular);
		const float radial=EnvironmentFalloff(std::sqrt(distance2),p.radius,p.falloff);
		float score=brightness*radial;
		if(box) {
			// Bake geometry/attenuation once at the eye. Use the same material
			// response and source specular flag as ordinary point lights.
			const float weight=radial*EnvironmentBoxEyeWeight(read,reinterpret_cast<const void*>(light),s.eye);
			p.eyeWeightedBox=true;
			for(float& c:p.color)c*=weight;
			score=brightness*weight;
		}
		if(!std::isfinite(score) || score<=1e-5f) {reject(5);continue;}
		++s.eligible;
		unsigned slot=0;
		for(unsigned j=1;j<kEnvironmentLights;++j)if(scores[j]<scores[slot])slot=j;
		if(score>scores[slot]) {scores[slot]=score;s.lights[slot]=p;}
	}
	for(unsigned j=0;j<kEnvironmentLights;++j)
		if(scores[j]>1e-5f)s.lights[s.lightCount++]=s.lights[j];
	s.localsValid=true;
}

// One same-frame portable read of camera, ambient and sun. The light list is a
// separate step because the native wrapper must hold the engine's list lock.
// Fixtures supply synthetic memory and mutants for both.
template<class Read>
EnvironmentLightingSample ReadEnvironmentFrame(Read&& read,EngineLightTypes types,
	std::uint32_t frame,double now,bool outdoors,bool layoutVerified) {
	EnvironmentLightingSample s{};
	s.frame=frame;
	s.timestamp=now;
	if(!layoutVerified || !types.state || !types.camera) {s.status="layout-mismatch";return s;}
	s.camera=ReadLightCameraMemory(read,reinterpret_cast<const void*>(types.camera),
		types.cameraVtable,now,outdoors,true);
	if(!s.camera.valid) {s.status="camera-unavailable";return s;}
	const void* camera=reinterpret_cast<const void*>(types.camera);
	s.cameraIdentity=types.camera;
	if(!read(camera,0xa0,s.eye.data(),12) || !FiniteRange(s.eye.data(),3,-1e7f,1e7f)) {s.status="invalid-eye";return s;}
	// NiCamera::worldToCam (0x120, CommonLib's verified NiCamera layout).
	// Do not reject valid lighting if projection is unavailable or unsupported.
	float clip[4][4]{};
	if(read(camera,0x120,clip,sizeof(clip)))s.projection=BuildMaterialProjection(s.camera.rows,clip);
	if(!ReadEnvironmentAmbient(read,reinterpret_cast<const void*>(types.state),s.ambient)) {s.status="ambient-unavailable";return s;}
	s.valid=true;
	s.status="ambient";
	if(outdoors && types.sky) {
		if(ReadEnvironmentSun(read,reinterpret_cast<const void*>(types.sky),types,s))s.status="ambient-sun";
	}
	return s;
}

#if defined(NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS)
// Only engine entry/context resolution is substituted. Production SafeRead,
// VirtualQuery, interlocked lock, capture, reset and SEH paths remain linked.
EngineLightTypes TestEngineLightTypes();
bool TestEngineWorldContext(bool& outdoors);
bool TestEngineLayout(const char*& reason);
void TestEngineAfterLock();
#endif

// Native entry points (EngineLighting.cpp). The draw hook only ever calls these;
// they never draw, never re-enter the renderer and never allocate per frame.
void EnableEngineLightingCapture(bool enabled) noexcept;
void ResetEngineLightingCapture() noexcept;
void CaptureEngineLightingFrame() noexcept;
EnvironmentLightingSample ReadEngineLightingFrame();
std::uint32_t EngineLightingFrameNumber() noexcept;
bool EngineLightingLayoutVerified() noexcept;
const char* EngineLightingLayoutReason() noexcept;
} // namespace ovl
