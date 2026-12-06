#include "ShaderCache.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#endif
namespace ovl {
namespace {
constexpr std::uint32_t rounds[]{
 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
 0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
 0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
 0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
 0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
 0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
 0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
 0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
constexpr std::size_t header=76;
constexpr char magic[]="NOVLCS01";
std::uint32_t LE(std::span<const std::uint8_t> b,std::size_t offset) noexcept {
 return std::uint32_t(b[offset])|(std::uint32_t(b[offset+1])<<8)|(std::uint32_t(b[offset+2])<<16)|(std::uint32_t(b[offset+3])<<24);
}
void Put(std::vector<std::uint8_t>& b,std::uint32_t value) {
 for(unsigned n=0;n<4;++n)b.push_back(static_cast<std::uint8_t>(value>>(n*8)));
}
void Part(std::vector<std::uint8_t>& b,std::string_view s) {
 if(s.size()>1024*1024)throw std::length_error("shader recipe component too large");
 Put(b,static_cast<std::uint32_t>(s.size()));b.insert(b.end(),s.begin(),s.end());
}
}
ShaderDigest ShaderSHA256(std::span<const std::uint8_t> input) noexcept {
 std::array<std::uint32_t,8> h{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
 const auto block=[&](const std::uint8_t* p) {
  std::uint32_t w[64]{};
  for(unsigned n=0;n<16;++n)for(unsigned j=0;j<4;++j)w[n]|=std::uint32_t(p[n*4+j])<<(24-j*8);
  for(unsigned n=16;n<64;++n) {
   auto a=w[n-15],b=w[n-2];
   w[n]=w[n-16]+(std::rotr(a,7)^std::rotr(a,18)^(a>>3))+w[n-7]+(std::rotr(b,17)^std::rotr(b,19)^(b>>10));
  }
  auto [a,b,c,d,e,f,g,v]=h;
  for(unsigned n=0;n<64;++n) {
   auto t=v+(std::rotr(e,6)^std::rotr(e,11)^std::rotr(e,25))+((e&f)^(~e&g))+rounds[n]+w[n];
   auto u=(std::rotr(a,2)^std::rotr(a,13)^std::rotr(a,22))+((a&b)^(a&c)^(b&c));
   v=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
  }
  h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=v;
 };
 std::size_t offset{};
 for(;input.size()-offset>=64;offset+=64)block(input.data()+offset);
 std::array<std::uint8_t,128> tail{};auto remainder=input.size()-offset;
 if(remainder)std::memcpy(tail.data(),input.data()+offset,remainder);
 tail[remainder]=0x80;auto size=remainder<56?64u:128u;
 auto bits=static_cast<std::uint64_t>(input.size())*8;
 for(unsigned n=0;n<8;++n)tail[size-1-n]=static_cast<std::uint8_t>(bits>>(n*8));
 block(tail.data());if(size==128)block(tail.data()+64);
 ShaderDigest result{};
 for(unsigned n=0;n<8;++n)for(unsigned j=0;j<4;++j)result[n*4+j]=static_cast<std::uint8_t>(h[n]>>(24-j*8));
 return result;
}
std::string ShaderDigestHex(const ShaderDigest& d) {
 constexpr char digits[]="0123456789abcdef";std::string result;result.reserve(64);
 for(auto b:d){result.push_back(digits[b>>4]);result.push_back(digits[b&15]);}return result;
}
bool ValidShaderContainer(std::span<const std::uint8_t> b) noexcept {
 if(b.size()<36 || b.size()>ShaderBytecodeCache::maxBytecode || std::memcmp(b.data(),"DXBC",4) || LE(b,20)!=1 || LE(b,24)!=b.size())return false;
 auto count=LE(b,28);if(!count || count>64 || 32+std::size_t(count)*4>b.size())return false;
 for(unsigned n=0;n<count;++n) {
  auto off=LE(b,32+n*4);
  if(off<32+count*4 || off>b.size()-8)return false;
  auto length=LE(b,off+4);if(length>b.size()-off-8)return false;
  for(unsigned j=0;j<n;++j) {
   auto prev=LE(b,32+j*4);auto end=std::size_t(prev)+8+LE(b,prev+4);
   if(off<end && prev<std::size_t(off)+8+length)return false;
  }
 }
 return true;
}
ShaderDigest ShaderBytecodeCache::Key(const ShaderCacheRecipe& r) {
 std::vector<std::uint8_t> bytes;Part(bytes,"NativeOverlays-DXBC-cache-v1");
 Part(bytes,r.source);Part(bytes,r.entry);Part(bytes,r.profile);Part(bytes,r.compiler);Put(bytes,r.flags);Part(bytes,r.options);
 return ShaderSHA256(bytes);
}
std::filesystem::path ShaderBytecodeCache::FileFor(const ShaderCacheRecipe& r) const {
 // Six fixed slots cap owned storage at 48 MiB plus small headers. No cleanup
 // scan, arbitrary entry filenames, temp-file rename or unbounded permutations.
 bool vertex=r.entry=="VSMain" && r.profile=="vs_5_0";
 bool pixel=(r.entry=="PSMain" || r.entry=="NVGlowPS" || r.entry=="NVGlowMaskPS" || r.entry=="NVHaloPS" || r.entry=="PSArtwork") && r.profile=="ps_5_0";
 if(!vertex && !pixel)return {};
 return _root/(std::string(r.entry)+"_"+std::string(r.profile)+".cache");
}
std::vector<std::uint8_t> ShaderBytecodeCache::Load(const ShaderCacheRecipe& r,bool* rejected) const noexcept {
 if(rejected)*rejected=false;
 try {
  auto path=FileFor(r);if(path.empty() || r.compiler.empty())return {};
  std::error_code ec;auto status=std::filesystem::symlink_status(path,ec);
  if(status.type()==std::filesystem::file_type::not_found)return {};
  if(rejected)*rejected=true;
  if(ec || !std::filesystem::is_regular_file(status) || std::filesystem::is_symlink(status))return {};
  std::ifstream in(path,std::ios::binary|std::ios::ate);auto size=in.tellg();
  if(!in || size<std::streamoff(header) || size>std::streamoff(header+maxBytecode))return {};
  std::vector<std::uint8_t> record(static_cast<std::size_t>(size));in.seekg(0);
  if(!in.read(reinterpret_cast<char*>(record.data()),static_cast<std::streamsize>(record.size())))return {};
  auto key=Key(r);
  if(std::memcmp(record.data(),magic,8) || !std::equal(key.begin(),key.end(),record.begin()+8) || LE(record,40)!=record.size()-header)return {};
  std::span<const std::uint8_t> payload(record.data()+header,record.size()-header);
  auto checksum=ShaderSHA256(payload);
  if(!std::equal(checksum.begin(),checksum.end(),record.begin()+44) || !ValidShaderContainer(payload))return {};
  if(rejected)*rejected=false;
  return {payload.begin(),payload.end()};
 }catch(...){return {};}
}
bool ShaderBytecodeCache::Store(const ShaderCacheRecipe& r,std::span<const std::uint8_t> bytes) const noexcept {
 try {
  auto path=FileFor(r);if(path.empty() || r.compiler.empty() || !ValidShaderContainer(bytes))return false;
  std::error_code ec;std::filesystem::create_directories(_root,ec);if(ec)return false;
  auto status=std::filesystem::symlink_status(path,ec);
  if(status.type()!=std::filesystem::file_type::not_found && (!std::filesystem::is_regular_file(status) || std::filesystem::is_symlink(status)))return false;
  auto key=Key(r),checksum=ShaderSHA256(bytes);
  std::vector<std::uint8_t> record(magic,magic+8);record.insert(record.end(),key.begin(),key.end());
  Put(record,static_cast<std::uint32_t>(bytes.size()));record.insert(record.end(),checksum.begin(),checksum.end());record.insert(record.end(),bytes.begin(),bytes.end());
#ifdef _WIN32
  // Exclusive writer: sharing violations are harmless cache-write failures.
  // Direct publication avoids MO2/usvfs rename pitfalls. Any interrupted record
  // is rejected by length/key/SHA-256 checks on the next read.
  HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(file==INVALID_HANDLE_VALUE)return false;
  DWORD written{};bool ok=WriteFile(file,record.data(),static_cast<DWORD>(record.size()),&written,nullptr) && written==record.size();
  CloseHandle(file);return ok;
#else
  std::ofstream out(path,std::ios::binary|std::ios::trunc);
  if(!out)return false;
  out.write(reinterpret_cast<const char*>(record.data()),static_cast<std::streamsize>(record.size()));out.close();return bool(out);
#endif
 }catch(...){return false;}
}
}
