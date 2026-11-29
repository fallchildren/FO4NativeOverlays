#include "../native/src/DirectionalLighting.h"
#include <cstring>
#include <cstdio>
#include <limits>
#include <array>
namespace {
int checks{},failures{};
void Check(bool ok,const char* name){++checks;if(!ok)++failures;std::printf("%s %s\n",ok?"PASS":"FAIL",name);}
bool Near(float a,float b){return std::abs(a-b)<.002f;}
bool Vector(const ovl::LightVector& v,float x,float y,float z){return Near(v[0],x)&&Near(v[1],y)&&Near(v[2],z);}
ovl::LightCameraSample Camera(float yaw=0,float pitch=0,float roll=0) {
	ovl::LightCameraSample v{};v.timestamp=10;v.valid=v.outdoors=true;
	const float sy=std::sin(yaw),cy=std::cos(yaw),sp=std::sin(pitch),cp=std::cos(pitch),sr=std::sin(roll),cr=std::cos(roll);
	const float f[3]{sy*cp,cy*cp,sp},u[3]{-sy*sp,-cy*sp,cp},r[3]{cy,-sy,0};
	for(int c=0;c<3;++c){v.rows[0][c]=f[c];v.rows[1][c]=u[c]*cr-r[c]*sr;v.rows[2][c]=r[c]*cr+u[c]*sr;}
	return v;
}
ovl::SunLightSample Sun(float x,float y,float z) {
	ovl::SunLightSample v{};v.timestamp=10;v.valid=v.directionValid=v.colorValid=true;
	v.worldRay[0]=x;v.worldRay[1]=y;v.worldRay[2]=z;v.dimmer=1;
	for(int c=0;c<3;++c)v.diffuse[c]=.75f;
	return v;
}
}
int main() {
	constexpr float halfPi=1.57079632679f;
	auto camera=Camera();auto sun=Sun(0,-1,0);auto result=ovl::BuildDirectionalLight(sun,camera,10.1);
	Check(result.valid && Vector(result.towardLight,0,0,-1),"light ahead projects away from viewer, not into camera");
	result=ovl::BuildDirectionalLight(Sun(0,1,0),camera,10.1);
	Check(result.valid && Vector(result.towardLight,0,0,1),"light behind camera illuminates view-facing normals");
	Check(Vector(ovl::BuildDirectionalLight(Sun(-1,0,0),camera,10.1).towardLight,1,0,0),"world light to right maps to screen +X");
	Check(Vector(ovl::BuildDirectionalLight(Sun(0,0,-1),camera,10.1).towardLight,0,1,0),"downward ray maps to light above, screen +Y");
	Check(Vector(ovl::BuildDirectionalLight(Sun(0,-1,0),Camera(halfPi),10.1).towardLight,-1,0,0),"fixed north light moves left after right quarter-turn");
	Check(Vector(ovl::BuildDirectionalLight(Sun(0,-1,0),Camera(2*halfPi),10.1).towardLight,0,0,1),"half-turn reverses front/back light");
	Check(Vector(ovl::BuildDirectionalLight(Sun(0,-1,0),Camera(0,halfPi),10.1).towardLight,0,-1,0),"looking straight up puts horizontal light below");
	Check(Vector(ovl::BuildDirectionalLight(Sun(0,0,-1),Camera(0,0,halfPi),10.1).towardLight,1,0,0),"full camera roll participates in light transform");
	Check(ovl::CameraLightBasisValid(Camera(.3f,.4f,.5f).rows),"combined canonical yaw/pitch/roll forms valid camera basis");
	camera.rows[1][2]=-1;
	Check(!ovl::CameraLightBasisValid(camera.rows),"reflected camera basis rejected");
	camera=Camera();camera.rows[1][2]=.5f;
	Check(!ovl::BuildDirectionalLight(sun,camera,10.1).valid,"malformed camera matrix cannot drive shading");
	camera=Camera();
	Check(!ovl::BuildDirectionalLight(sun,camera,10.26).valid,"camera samples older than quarter-second rejected");
	auto stale=sun;stale.timestamp=8;
	Check(!ovl::BuildDirectionalLight(stale,camera,10.1).valid,"stale engine light rejected");
	stale.timestamp=11;
	Check(!ovl::BuildDirectionalLight(stale,camera,10.1).valid,"future light timestamps rejected");
	camera.outdoors=false;result=ovl::BuildDirectionalLight(sun,camera,10.1);
	Check(!result.valid && std::strcmp(result.reason,"interior")==0,"interior uses authored fallback");
	camera=Camera();sun=Sun(0,1,0);sun.worldRay[1]=0;
	Check(!ovl::BuildDirectionalLight(sun,camera,10.1).valid,"zero ray is not repaired into plausible direction");
	sun=Sun(0,1,0);sun.worldRay[1]=2;
	Check(!ovl::BuildDirectionalLight(sun,camera,10.1).valid,"non-unit corrupt ray rejected before normalization");
	sun=Sun(0,1,0);sun.diffuse[0]=NAN;
	Check(!ovl::BuildDirectionalLight(sun,camera,10.1).valid,"nonfinite input rejected even if producer validity set");
	sun=Sun(0,1,0);sun.diffuse[0]=16;sun.dimmer=8;result=ovl::BuildDirectionalLight(sun,camera,10.1);
	Check(result.valid && result.color[0]==1 && result.color[1]==1,"raw engine colour bounded without increasing authored key budget");
	sun=Sun(0,1,0);sun.dimmer=0;result=ovl::BuildDirectionalLight(sun,camera,10.1);
	Check(result.valid && result.color[0]==0,"zero night intensity is valid, not bright fallback");
	ovl::ShaderQuadConstants q{};q.surface[0]=1;q.tint[3]=.27f;q.surface[1]=1.16f;
	for(int c=0;c<3;++c){q.keyColor[c]=.18f;q.fillColor[c]=.08f;q.interiorAmbient[c]=.58f;q.tint[c]=.45f;q.fillDirection[c]=.7f;}
	auto baseline=q;result=ovl::BuildDirectionalLight(Sun(0,1,0),camera,10.1);
	Check(ovl::ApplyDirectionalLight(q,result) && Near(q.keyColor[0],.135f) && q.keyDirection[2]==1,"actual shared constants helper changes key direction/colour");
	Check(std::memcmp(q.fillColor,baseline.fillColor,sizeof(q.fillColor))==0 &&
		std::memcmp(q.interiorAmbient,baseline.interiorAmbient,sizeof(q.interiorAmbient))==0 &&
		std::memcmp(q.tint,baseline.tint,sizeof(q.tint))==0 && q.surface[1]==baseline.surface[1],"powered fill, ambient, gains, alpha and normal strength preserved");
	q=baseline;const auto sideLight=ovl::BuildDirectionalLight(Sun(-1,0,0),camera,10.1);
	Check(ovl::ApplyDirectionalLight(q,sideLight) && q.keyDirection[0]==1 && q.keyDirection[2]==0,
		"constant upload helper cannot replace world direction with fixed screen key");
	q=baseline;ovl::DirectionalLightInput invalid{};
	Check(!ovl::ApplyDirectionalLight(q,invalid) && std::memcmp(&q,&baseline,sizeof(q))==0,"invalid input preserves all 272 bytes of authored fallback");
	q=baseline;q.glass[0]=1;auto saved=q;
	Check(!ovl::ApplyDirectionalLight(q,result) && std::memcmp(&q,&saved,sizeof(q))==0,"glass constants untouched");
	q=baseline;q.surface[0]=0;saved=q;
	Check(!ovl::ApplyDirectionalLight(q,result) && std::memcmp(&q,&saved,sizeof(q))==0,"unmapped layers untouched");
	q=baseline;result.towardLight={0,0,0};
	Check(!ovl::ApplyDirectionalLight(q,result) && std::memcmp(&q,&baseline,sizeof(q))==0,"bad transformed direction cannot modify constants");
	Check(ovl::DirectionalPocRequested("sun") && ovl::DirectionalPocRequested("sun\n") && ovl::DirectionalPocRequested("sun\r\n"),"explicit bounded developer opt-in accepted");
	Check(!ovl::DirectionalPocRequested("") && !ovl::DirectionalPocRequested("sun extra") && !ovl::DirectionalPocRequested("sweep"),"absent/invalid controls cannot enable native lighting or diagnostic sweep");
	std::array<std::byte,0x1a0> memory{};
	std::uintptr_t vt=0x1234;std::memcpy(memory.data(),&vt,sizeof(vt));
	camera=Camera(.2f,.3f,.4f);
	for(int r=0;r<3;++r)std::memcpy(memory.data()+0x70+r*16,camera.rows[r],3*sizeof(float));
	const auto read=[&](const void* ptr,std::size_t off,void* dest,std::size_t n){
		if(ptr!=memory.data() || off>memory.size() || n>memory.size()-off)return false;
		std::memcpy(dest,memory.data()+off,n);return true;};
	auto sampled=ovl::ReadLightCameraMemory(read,memory.data(),vt,10,true,true);
	Check(sampled.valid && std::memcmp(sampled.rows,camera.rows,sizeof(camera.rows))==0,"actual camera memory core decodes padded rows without transposing");
	Check(!ovl::ReadLightCameraMemory(read,memory.data(),vt+1,10,true,true).valid,"camera vtable identity checked");
	Check(!ovl::ReadLightCameraMemory(read,memory.data(),vt,10,true,false).valid,"camera layout failure closes reader");
	Check(!sampled.Fresh(9) && !sampled.Fresh(10.3) && sampled.Fresh(10.1),"camera validity freshness independent of position");
	std::printf("directional lighting: %d checks, %d failures\n",checks,failures);return failures ? 1:0;
}
