#include "../native/src/EngineLighting.h"
#include <thread>
namespace ovl {
EngineLightTypes TestEngineLightTypes(){return {};}
bool TestEngineWorldContext(bool&){return false;}
bool TestEngineLayout(const char*& reason){reason="fixture";return true;}
void TestEngineAfterLock(){}
}
#define NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS
#include "../native/src/EngineLighting.cpp"
#undef NATIVE_OVERLAYS_ENGINE_CAPTURE_TESTS
// Uses the actual Windows read primitive. No engine objects or addresses.
static int CheckEngineReadValidation() {
 int failures=0;auto check=[&](bool ok,const char* name){std::cout<<(ok?"PASS ":"FAIL ")<<name<<'\n';if(!ok)++failures;};
 SYSTEM_INFO info{};GetSystemInfo(&info);const auto page=info.dwPageSize;
 auto* memory=static_cast<unsigned char*>(VirtualAlloc(nullptr,page*2,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
 if(!memory)throw std::runtime_error("validation fixture allocation");
 memory[0]=42;unsigned char byte=0;
 ovl::readRegions.Reset(true);ovl::capturing=true;
 for(int i=0;i<100;++i)if(!ovl::SafeRead(memory,0,&byte,1)||byte!=42)++failures;
 check(ovl::readRegions.queries==1&&ovl::readRegions.hits==99,"one capture reuses positive region bounds without rereading OS metadata");
 bool isolated=false;std::thread other([&]{isolated=!ovl::readRegions.active&&!ovl::capturing;ovl::readRegions.Reset(true);ovl::readRegions.Remember(0x20000,0x1000);});other.join();
 check(isolated&&ovl::readRegions.queries==1&&ovl::readRegions.hits==99,"permission cache and measurement state are isolated per thread");
 ovl::readRegions.Reset(false);
 for(int i=0;i<100;++i)if(!ovl::SafeRead(memory,0,&byte,1)||byte!=42)++failures;
 check(ovl::readRegions.queries==100,"uncached A/B returns identical bytes with 100 fresh queries");
 DWORD old{};VirtualProtect(memory+page,page,PAGE_NOACCESS,&old);ovl::readRegions.Reset(true);
 check(!ovl::Readable(memory+page-1,2),"cached validation never crosses inaccessible region bounds");
 check(ovl::Readable(memory,1),"readable fixture admitted");
 VirtualProtect(memory,page,PAGE_READONLY,&old);
 check(!ovl::Writable(memory,1),"lock/write validation never trusts old cached write permissions");
 VirtualProtect(memory,page,PAGE_NOACCESS,&old);
 check(!ovl::SafeRead(memory,0,&byte,1),"permission invalidation inside one capture returns false through leaf SEH");
 ovl::readRegions.Reset(true);
 check(!ovl::SafeRead(memory,0,&byte,1),"next capture revalidates changed page permissions");
 check(!ovl::Readable(nullptr,1)&&!ovl::Readable(reinterpret_cast<void*>(UINTPTR_MAX),2),"null and overflow are rejected before cached access");
 ovl::capturing=false;ovl::readRegions.Reset(false);VirtualFree(memory,0,MEM_RELEASE);
 return failures;
}
