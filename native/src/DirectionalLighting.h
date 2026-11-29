#pragma once
#include "SunLight.h"
#include "ShaderConstants.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace ovl {
using LightVector = std::array<float,3>;

struct LightCameraSample {
	// NiCamera world rotation ROWS: forward, up, right. Verified against its
	// perspective projection: homogeneous W uses row0; screen X/Y use row2/row1.
	float rows[3][3]{};
	double timestamp{};
	bool valid{}, outdoors{};
	bool Fresh(double now) const { const double age=now-timestamp;
		return valid && std::isfinite(age) && age>=0 && age<=.25; }
};
inline bool CameraLightBasisValid(const float rows[3][3]) {
	if(!OrthonormalRows(rows))return false;
	const float determinant=rows[0][0]*(rows[1][1]*rows[2][2]-rows[1][2]*rows[2][1])
		-rows[0][1]*(rows[1][0]*rows[2][2]-rows[1][2]*rows[2][0])
		+rows[0][2]*(rows[1][0]*rows[2][1]-rows[1][1]*rows[2][0]);
	return std::isfinite(determinant) && std::abs(determinant-1.f)<.04f;
}
// Shared bounded camera-memory core; no engine calls or pointer ownership.
template<class Read>
LightCameraSample ReadLightCameraMemory(Read&& read,const void* camera,std::uintptr_t vtable,
	double now,bool outdoors,bool layoutVerified) {
	LightCameraSample sample{};sample.timestamp=now;sample.outdoors=outdoors;
	std::uintptr_t found{};
	if(!layoutVerified || !camera || !vtable || !read(camera,0,&found,sizeof(found)) || found!=vtable)return sample;
	for(int row=0;row<3;++row) {
		float padded[4]{};
		if(!read(camera,0x70+row*sizeof(padded),padded,sizeof(padded)))return sample;
		for(int col=0;col<3;++col)sample.rows[row][col]=padded[col];
	}
	sample.valid=CameraLightBasisValid(sample.rows);return sample;
}
struct DirectionalLightInput {
	LightVector towardLight{0,0,1}, color{};
	bool valid{};
	const char* reason{"disabled"};
};
inline DirectionalLightInput BuildDirectionalLight(const SunLightSample& sun,const LightCameraSample& camera,double now) {
	DirectionalLightInput result{};
	if(!sun.Fresh(now) || !sun.directionValid || !sun.colorValid) {result.reason="sun-unavailable";return result;}
	if(!camera.Fresh(now) || !CameraLightBasisValid(camera.rows)) {result.reason="camera-unavailable";return result;}
	if(!camera.outdoors) {result.reason="interior";return result;}
	float ray[3]{};
	if(!UnitLightVector(sun.worldRay,ray) || !FiniteRange(sun.diffuse,3,0,16) ||
		!std::isfinite(sun.dimmer) || sun.dimmer<0 || sun.dimmer>8) {result.reason="invalid-input";return result;}
	// Sun::Update negates sky-node position before assigning the light row.
	// Shader Lambert expects TOWARD light, +Y screen up, +Z toward viewer.
	float components[3]{};
	for(int row=0;row<3;++row)for(int c=0;c<3;++c)components[row]-=camera.rows[row][c]*ray[c];
	const float view[3]{components[2],components[1],-components[0]};
	float normalized[3]{};
	if(!UnitLightVector(view,normalized)) {result.reason="invalid-view-direction";return result;}
	for(int c=0;c<3;++c) {result.towardLight[c]=normalized[c];result.color[c]=std::clamp(sun.diffuse[c]*sun.dimmer,0.f,1.f);}
	result.valid=true;result.reason="active";return result;
}
inline bool ApplyDirectionalLight(ShaderQuadConstants& q,const DirectionalLightInput& light) {
	if(!light.valid || q.surface[0]<.5f || q.glass[0]>.5f)return false;
	float direction[3]{};
	if(!UnitLightVector(light.towardLight.data(),direction) || !FiniteRange(light.color.data(),3,0,1))return false;
	// Reuse key slot: no shader/ABI extension and no additional light budget.
	// Keep authored ambient, manual gains and the independently powered fill.
	for(int c=0;c<3;++c) {q.keyDirection[c]=direction[c];q.keyColor[c]*=light.color[c];}
	return true;
}
// Fixture-only obvious sweep; never wired into native gameplay controls.
inline void ApplyDiagnosticSweep(ShaderQuadConstants& q,const LightVector& direction) {
	if(q.surface[0]<.5f || q.glass[0]>.5f)return;
	for(int c=0;c<3;++c) {q.keyDirection[c]=direction[c];q.keyColor[c]=3.f;q.fillColor[c]=0;
		q.interiorAmbient[c]=.04f;q.tint[c]=1;}
}
inline bool DirectionalPocRequested(std::string_view text) {
	// Exact, bounded developer opt-in. No normal config/API changes.
	return text=="sun" || text=="sun\n" || text=="sun\r\n";
}
} // namespace ovl
