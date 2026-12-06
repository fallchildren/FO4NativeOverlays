#include "MaterialDiagnostics.h"
#include "Json.h"
#include <algorithm>
#include <chrono>
#include <fstream>

namespace ovl {
bool ParseMaterialDiagnosticControl(std::string_view text,MaterialDiagnosticControl& result) noexcept {
    result={};
    try {
        if(text.empty() || text.size()>4096)return false;
        std::string error;const auto root=json::Value::Parse(std::string(text),error);
        if(!error.empty() || !root.IsObject())return false;
        constexpr std::array<std::string_view,21> keys{"schemaVersion","enabled","owner","mode","source",
            "exposureStops","flatNormals","neutralAlbedo","unoccluded","neutralActorGain","logLights","note","directionalVisibilityOff","sceneReflectionOff","directSpecularOff","nvGlow","sampleNVGlow","nvHalation","nvReferenceTone","nvHalationBoost","profile"};
        for(const auto& [key,value]:root.AsObject())
            if(std::find(keys.begin(),keys.end(),key)==keys.end())return false;
        const auto* schema=root.Find("schemaVersion");
        if(!schema || !schema->IsNumber() || schema->AsDouble()!=1)return false;
        MaterialDiagnosticControl control;
        for(auto entry:{std::pair{"enabled",&control.enabled},std::pair{"profile",&control.profile},std::pair{"flatNormals",&control.flatNormals},
                       std::pair{"neutralAlbedo",&control.neutralAlbedo},std::pair{"unoccluded",&control.unoccluded},
                       std::pair{"neutralActorGain",&control.neutralActorGain},std::pair{"logLights",&control.logLights},std::pair{"sampleNVGlow",&control.sampleNVGlow},std::pair{"nvHalation",&control.nvHalation},std::pair{"nvHalationBoost",&control.nvHalationBoost},std::pair{"nvReferenceTone",&control.nvReferenceTone},
                       std::pair{"directionalVisibilityOff",&control.directionalVisibilityOff},
                       std::pair{"sceneReflectionOff",&control.sceneReflectionOff},
                       std::pair{"directSpecularOff",&control.directSpecularOff}}) {
            if(const auto* value=root.Find(entry.first)) {
                if(!value->IsBool())return false;
                *entry.second=value->AsBool();
            }
        }
        control.nvReferenceToneOverride=root.Find("nvReferenceTone")!=nullptr;
        if(const auto* value=root.Find("owner")) {
            if(!value->IsString() || value->AsString().size()>128)return false;
            for(unsigned char ch:value->AsString())if(ch<32 || ch==127)return false;
            std::copy(value->AsString().begin(),value->AsString().end(),control.owner.begin());
        }
        if(control.enabled && !control.owner[0])return false;
        if(const auto* value=root.Find("mode")) {
            if(!value->IsString())return false;
            const auto found=std::find(kMaterialDiagnosticModes.begin(),kMaterialDiagnosticModes.end(),value->AsString());
            if(found==kMaterialDiagnosticModes.end())return false;
            control.mode=static_cast<unsigned>(found-kMaterialDiagnosticModes.begin());
        }
        if(const auto* value=root.Find("source")) {
            if(!value->IsString())return false;
            const auto found=std::find(kMaterialDiagnosticSources.begin(),kMaterialDiagnosticSources.end(),value->AsString());
            if(found==kMaterialDiagnosticSources.end())return false;
            control.source=static_cast<unsigned>(found-kMaterialDiagnosticSources.begin());
        }
        if(const auto* value=root.Find("nvGlow")) {
            if(!value->IsString())return false;
            const auto& mode=value->AsString();
            if(mode=="off")control.nvGlow=NVGlowMode::Off;
            else if(mode=="source-only")control.nvGlow=NVGlowMode::SourceOnly;
            else if(mode=="on")control.nvGlow=NVGlowMode::On;
            else return false;
        }
        if(const auto* value=root.Find("exposureStops")) {
            if(!value->IsNumber() || !std::isfinite(value->AsDouble()) || std::abs(value->AsDouble())>8)return false;
            control.exposureStops=value->AsFloat();
        }
        if(const auto* value=root.Find("note")) {
            if(!value->IsString() || value->AsString().size()>256)return false;
            std::copy(value->AsString().begin(),value->AsString().end(),control.note.begin());
        }
        result=control;return true;
    } catch(...) {return false;}
}
MaterialDiagnosticSnapshot ReadMaterialDiagnosticFile(const std::filesystem::path& path) noexcept {
    MaterialDiagnosticSnapshot result;
    try {
        std::error_code ec;const auto status=std::filesystem::symlink_status(path,ec);
        if(status.type()==std::filesystem::file_type::not_found || ec==std::errc::no_such_file_or_directory)return result;
        if(ec || !std::filesystem::is_regular_file(status)) {result.status=MaterialDiagnosticStatus::ReadFailed;return result;}
        std::ifstream file(path,std::ios::binary);std::array<char,4097> data{};
        if(!file) {result.status=MaterialDiagnosticStatus::ReadFailed;return result;}
        file.read(data.data(),data.size());const auto count=file.gcount();
        if(file.bad()) {result.status=MaterialDiagnosticStatus::ReadFailed;return result;}
        result.status=ParseMaterialDiagnosticControl(std::string_view(data.data(),static_cast<std::size_t>(count)),result.control)
            ? MaterialDiagnosticStatus::Ready : MaterialDiagnosticStatus::Invalid;
    } catch(...) {result={};result.status=MaterialDiagnosticStatus::ReadFailed;}
    return result;
}
bool MaterialDiagnosticWatcher::Start(std::filesystem::path path) noexcept {
    try {
        std::scoped_lock lock(_mutex);
        if(_stop)return false;
        if(_thread.joinable())return _path==path;
        _path=std::move(path);_thread=std::thread([this]{Run();});return true;
    } catch(...) {return false;}
}
void MaterialDiagnosticWatcher::Stop() noexcept {
    {std::scoped_lock lock(_mutex);_stop=true;}
    _wake.notify_all();if(_thread.joinable())_thread.join();
}
MaterialDiagnosticSnapshot MaterialDiagnosticWatcher::Snapshot() const noexcept {
    std::scoped_lock lock(_mutex);return _snapshot;
}
void MaterialDiagnosticWatcher::Run() noexcept {
    for(;;) {
        auto next=ReadMaterialDiagnosticFile(_path);
        std::unique_lock lock(_mutex);if(_stop)return;
        if(next.control!=_snapshot.control || next.status!=_snapshot.status || !_snapshot.revision) {
            next.revision=_snapshot.revision+1;_snapshot=next;
        }
        if(_wake.wait_for(lock,std::chrono::milliseconds(250),[this]{return _stop;}))return;
    }
}
} // namespace ovl
