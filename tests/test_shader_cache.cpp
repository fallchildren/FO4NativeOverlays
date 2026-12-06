#include "../native/src/ShaderCache.h"
#include <algorithm>
#include <iterator>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>
namespace {
unsigned checks{};
void Check(bool ok,const char* text){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",text);std::exit(1);}}
void Put(std::vector<std::uint8_t>& b,unsigned off,std::uint32_t x){for(unsigned n=0;n<4;++n)b[off+n]=static_cast<std::uint8_t>(x>>(8*n));}
std::vector<std::uint8_t> Container(){std::vector<std::uint8_t>b(44);std::copy_n("DXBC",4,b.begin());Put(b,20,1);Put(b,24,44);Put(b,28,1);Put(b,32,36);std::copy_n("SHDR",4,b.begin()+36);return b;}
void Write(const std::filesystem::path& p,const std::vector<std::uint8_t>& b){std::ofstream f(p,std::ios::binary|std::ios::trunc);f.write(reinterpret_cast<const char*>(b.data()),b.size());}
std::vector<std::uint8_t> Read(const std::filesystem::path& p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
std::string Hash(std::string_view s){return ovl::ShaderDigestHex(ovl::ShaderSHA256({reinterpret_cast<const std::uint8_t*>(s.data()),s.size()}));}
}
int main(){
 using namespace ovl;namespace fs=std::filesystem;
 Check(Hash("")=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","SHA256 empty");
 Check(Hash("abc")=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","SHA256 abc");
 Check(Hash("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")=="248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1","SHA256 multi-block padding");
 Check(Hash(std::string(1000000,'a'))=="cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0","SHA256 million-a");
 auto root=fs::temp_directory_path()/("novl-cache-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 fs::create_directories(root);ShaderBytecodeCache cache(root/"records");
 ShaderCacheRecipe recipe{"source","PSMain","ps_5_0","compiler-hash",7};auto payload=Container();
 Check(ValidShaderContainer(payload),"container structure accepted");bool rejected{};
 Check(cache.Load(recipe,&rejected).empty()&&!rejected,"missing cache is ordinary miss");
 Check(cache.Store(recipe,payload)&&cache.Load(recipe)==payload,"round trip");
 auto baseKey=ShaderBytecodeCache::Key(recipe);
 for(unsigned n=0;n<6;++n){auto r=recipe;switch(n){case 0:r.source="source edit";break;case 1:r.entry="NVGlowPS";break;case 2:r.profile="ps_4_0";break;case 3:r.compiler="different compiler";break;case 4:r.flags^=1;break;default:r.options="changed macro/include policy";}
  Check(ShaderBytecodeCache::Key(r)!=baseKey,"all compilation inputs invalidate key");Check(cache.Load(r).empty(),"changed recipe misses");}
 for(auto index:{0u,8u,40u,44u,76u}){Check(cache.Store(recipe,payload),"restore record");auto record=Read(cache.FileFor(recipe));record[index]^=0x5a;Write(cache.FileFor(recipe),record);rejected=false;
  Check(cache.Load(recipe,&rejected).empty()&&rejected,"corrupt magic/key/length/hash/payload rejected");}
 Check(cache.Store(recipe,payload),"restore before truncation");auto record=Read(cache.FileFor(recipe));record.resize(record.size()-1);Write(cache.FileFor(recipe),record);
 Check(cache.Load(recipe).empty(),"partial write rejected");
 Check(cache.Store(recipe,payload),"restore before trailing data");record=Read(cache.FileFor(recipe));record.push_back(0);Write(cache.FileFor(recipe),record);
 Check(cache.Load(recipe).empty(),"trailing bytes rejected");
 fs::resize_file(cache.FileFor(recipe),ShaderBytecodeCache::maxBytecode+77);Check(cache.Load(recipe).empty(),"oversized file rejected without payload allocation");
 for(auto index:{0u,20u,24u,28u,32u,40u}){auto b=payload;b[index]^=0xff;Check(!ValidShaderContainer(b)&&!cache.Store(recipe,b),"malformed DXBC rejected");}
 auto bad=recipe;bad.entry="../escape";Check(cache.FileFor(bad).empty()&&!cache.Store(bad,payload),"entry filenames restricted");
 bad=recipe;bad.compiler="";Check(!cache.Store(bad,payload)&&cache.Load(bad).empty(),"unknown compiler disables caching");
 Write(root/"blocker",{1});ShaderBytecodeCache blocked(root/"blocker"/"cache");Check(!blocked.Store(recipe,payload),"write failure is nonthrowing");
 for(auto entry:{"VSMain","PSMain","NVGlowPS","NVGlowMaskPS","NVHaloPS","PSArtwork"}){auto r=recipe;r.entry=entry;r.profile=r.entry=="VSMain"?"vs_5_0":"ps_5_0";Check(cache.Store(r,payload),"fixed per-entry slot available");}
 Check(std::distance(fs::directory_iterator(root/"records"),fs::directory_iterator{})==6,"cache uses six bounded slots");
 std::atomic<bool> failed{};auto a=recipe,b=recipe;b.source="concurrent source";auto second=payload;second[36]='X';
 auto writerA=std::thread([&]{for(unsigned n=0;n<120;++n)cache.Store(a,payload);});
 auto writerB=std::thread([&]{for(unsigned n=0;n<120;++n)cache.Store(b,second);});
 for(unsigned n=0;n<240;++n){auto x=cache.Load(a),y=cache.Load(b);if((!x.empty()&&x!=payload)||(!y.empty()&&y!=second))failed=true;}
 writerA.join();writerB.join();Check(!failed,"racing reads are valid hits or misses, never mixed payload");
 fs::remove(cache.FileFor(recipe));std::error_code ec;fs::create_symlink(root/"blocker",cache.FileFor(recipe),ec);
 if(!ec){Check(!cache.Store(recipe,payload)&&cache.Load(recipe).empty(),"symlink cache leaves rejected");Check(Read(root/"blocker")==std::vector<std::uint8_t>{1},"symlink target unchanged");}
 fs::remove_all(root);std::printf("shader cache: %u checks, 0 failures\n",checks);
}
