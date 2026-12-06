#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace ovl {
using ShaderDigest=std::array<std::uint8_t,32>;
ShaderDigest ShaderSHA256(std::span<const std::uint8_t> bytes) noexcept;
std::string ShaderDigestHex(const ShaderDigest& digest);
bool ValidShaderContainer(std::span<const std::uint8_t> bytes) noexcept;
struct ShaderCacheRecipe {
    std::string_view source,entry,profile,compiler;
    std::uint32_t flags{};
    // Must track the actual D3DCompile invocation; no external includes/macros
    // are supported by the current loader. Changing this policy changes the key.
    std::string_view options{"source=layer.hlsl;macros=none;includes=disabled;flags2=0"};
};
class ShaderBytecodeCache {
public:
    static constexpr std::size_t maxBytecode=8*1024*1024;
    explicit ShaderBytecodeCache(std::filesystem::path root):_root(std::move(root)){}
    std::vector<std::uint8_t> Load(const ShaderCacheRecipe& recipe,bool* rejected=nullptr) const noexcept;
    bool Store(const ShaderCacheRecipe& recipe,std::span<const std::uint8_t> bytes) const noexcept;
    std::filesystem::path FileFor(const ShaderCacheRecipe& recipe) const;
    static ShaderDigest Key(const ShaderCacheRecipe& recipe);
private:
    std::filesystem::path _root;
};
}
