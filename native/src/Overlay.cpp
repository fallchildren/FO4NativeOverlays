#include "Overlay.h"

#include "Json.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>
#include <initializer_list>

namespace ovl
{
	namespace
	{
		std::string Lower(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return s;
		}
	}

	bool ParseAnchor(const std::string& text, Anchor& out) noexcept
	{
		const std::string v = Lower(text);
		if (v == "fill") {
			out = Anchor::Fill;
		} else if (v == "fit") {
			out = Anchor::Fit;
		} else if (v == "cover") {
			out = Anchor::Cover;
		} else if (v == "bottom-left") {
			out = Anchor::BottomLeft;
		} else if (v == "bottom-right") {
			out = Anchor::BottomRight;
		} else if (v == "top-left") {
			out = Anchor::TopLeft;
		} else if (v == "top-right") {
			out = Anchor::TopRight;
		} else if (v == "center") {
			out = Anchor::Center;
		} else {
			return false;
		}
		return true;
	}

	bool ParseBlend(const std::string& text, Blend& out) noexcept
	{
		const std::string v = Lower(text);
		if (v == "normal") {
			out = Blend::Normal;
		} else if (v == "additive" || v == "add") {
			out = Blend::Additive;
		} else {
			return false;
		}
		return true;
	}

	namespace
	{
		// Reject the definition as a whole; silently skipping one bad layer
		// would violate atomic replacement and can expose the wrong coverage.
		struct ParseContext
		{
			std::string& error;

			bool Fail(const std::string& message)
			{
				error = message;
				return false;
			}
		};

		bool ParseLightVector(const json::Value& node, const char* key, LightRGB& out,
			bool direction, ParseContext& ctx)
		{
			const auto* value = node.Find(key);
			if (!value) return true;
			if (!value->IsArray() || value->AsArray().size() != 3)
				return ctx.Fail(std::string("interiorLighting ") + key + " requires three numbers");
			LightRGB result{};
			for (int i=0; i<3; ++i) {
				const auto& element = value->AsArray()[i];
				if (!element.IsNumber() || !std::isfinite(element.AsFloat()))
					return ctx.Fail("interiorLighting vectors must contain finite numbers");
				result[i] = direction ? element.AsFloat() : std::clamp(element.AsFloat(), 0.0f, 4.0f);
			}
			if (direction) {
				const double length = std::sqrt(double(result[0])*result[0] + double(result[1])*result[1] + double(result[2])*result[2]);
				if (length < 1e-6) return ctx.Fail("interior light direction must not be zero");
				for (auto& v : result) v = static_cast<float>(v / length);
			}
			out = result;
			return true;
		}

		bool NumericFields(const json::Value& node, std::initializer_list<const char*> keys, ParseContext& ctx)
		{
			for(const auto* key:keys)if(const auto* v=node.Find(key);v && (!v->IsNumber() || !std::isfinite(v->AsFloat())))
				return ctx.Fail(std::string(key)+" must be finite numeric");
			return true;
		}
		bool BooleanFields(const json::Value& node, std::initializer_list<const char*> keys, ParseContext& ctx)
		{
			for(const auto* key:keys)if(const auto* v=node.Find(key);v && !v->IsBool())return ctx.Fail(std::string(key)+" must be boolean");
			return true;
		}
		// Unknown keys are authoring errors, not silent no-ops: a typo used to parse clean
		// and render something different from what the definition asked for.
		bool OnlyFields(const json::Value& node, std::initializer_list<const char*> keys, ParseContext& ctx,
			const char* prefix)
		{
			for(const auto& member:node.AsObject()) {
				bool known=false;
				for(const auto* key:keys)if(member.first==key){known=true;break;}
				if(!known)return ctx.Fail(std::string(prefix)+" has unknown field \""+member.first+"\"");
			}
			return true;
		}
		bool SafeText(const std::string& value, std::size_t max)
		{ return value.size()<=max && std::none_of(value.begin(),value.end(),[](unsigned char c){return c<32;}); }
		bool StringArray(const json::Value& node, const char* key, std::vector<std::string>& out, ParseContext& ctx)
		{
			const auto* value=node.Find(key);if(!value)return true;
			if(!value->IsArray() || value->AsArray().size()>64)return ctx.Fail(std::string(key)+" requires at most 64 strings");
			for(const auto& v:value->AsArray()) {
				if(!v.IsString() || !SafeText(v.AsString(),128))return ctx.Fail(std::string(key)+" requires bounded strings without controls");
				out.push_back(v.AsString());
			}
			return true;
		}
		bool ParseMotion(const json::Value& node, Motion& m, ParseContext& ctx)
		{
			if(!node.IsObject())return ctx.Fail("motion profile must be an object");
			if(!NumericFields(node,{"locomotionGain","accelerationGain","landingGain","rollGain","maxRoll","gain","maxOffset","turnLag","sprintBob","hitKick","fireKick"},ctx))return false;
			m.locomotionGain = std::clamp(node.GetFloat("locomotionGain", m.locomotionGain), 0.0f, 0.02f);
			m.accelerationGain = std::clamp(node.GetFloat("accelerationGain", m.accelerationGain), 0.0f, 1.0f);
			m.landingGain = std::clamp(node.GetFloat("landingGain", m.landingGain), 0.0f, 1.0f);
			m.rollGain = std::clamp(node.GetFloat("rollGain", m.rollGain), 0.0f, 0.1f);
			m.maxRoll = std::clamp(node.GetFloat("maxRoll", m.maxRoll), 0.0f, 0.05f);
			m.gain = std::clamp(node.GetFloat("gain", m.gain), 0.0f, 0.1f);
			m.maxOffset = std::clamp(node.GetFloat("maxOffset", m.maxOffset), 0.0f, 0.05f);
			m.turnLag = std::clamp(node.GetFloat("turnLag", m.turnLag), 0.0f, 2.0f);
			m.sprintBob = node.GetFloat("sprintBob", m.sprintBob);
			m.hitKick = node.GetFloat("hitKick", m.hitKick);
			m.fireKick = node.GetFloat("fireKick", m.fireKick);
			return true;
		}

		bool ParseLayer(const json::Value& node, Layer& out, ParseContext& ctx)
		{
			for(const auto* key:{"texture","normalMap","materialMap","motionGroup"})if(const auto* v=node.Find(key)) {
				if(!v->IsString() || !SafeText(v->AsString(),key==std::string_view("motionGroup") ? 128 : 1024))return ctx.Fail(std::string(key)+" must be a bounded string without control characters");
			}
			if(!NumericFields(node,{"normalStrength","roughness","depth","opacity","minimumAmbient"},ctx) || !BooleanFields(node,{"scriptTint","lighting","oversized"},ctx))return false;
			out.texture = node.GetString("texture");
			out.motionGroup = node.GetString("motionGroup");
			out.normalMap = node.GetString("normalMap");
			if (const auto* material = node.Find("materialMap"); material && !material->IsString())
				return ctx.Fail("materialMap must be a string");
			out.materialMap = node.GetString("materialMap");
			if (!out.materialMap.empty() && out.normalMap.empty())
				return ctx.Fail("materialMap requires normalMap");
			out.normalStrength = node.GetFloat("normalStrength", 1.0f);
			out.roughness = node.GetFloat("roughness", 0.7f);
			if (!std::isfinite(out.normalStrength) || !std::isfinite(out.roughness))
				return ctx.Fail("normalStrength and roughness must be finite");
			out.normalStrength = std::clamp(out.normalStrength, 0.0f, 4.0f);
			out.roughness = std::clamp(out.roughness, 0.04f, 1.0f);
			out.minimumAmbient=node.GetFloat("minimumAmbient",0.f);
			if(!std::isfinite(out.minimumAmbient)||out.minimumAmbient<0.f||out.minimumAmbient>.1f)
				return ctx.Fail("minimumAmbient must be finite in 0..0.1");
			if (const auto* breath = node.Find("breath")) {
				if (!breath->IsObject()) return ctx.Fail("breath must be an object");
				if(!NumericFields(*breath,{"maxOpacity"},ctx) || !BooleanFields(*breath,{"enabled"},ctx))return false;
				out.breath = breath->GetBool("enabled", true);
				out.breathMaxOpacity = breath->GetFloat("maxOpacity", 0.12f);
				if (!std::isfinite(out.breathMaxOpacity)) return ctx.Fail("breath maxOpacity must be finite");
				out.breathMaxOpacity = std::clamp(out.breathMaxOpacity, 0.0f, 0.3f);
			}
			if (const auto* glass=node.Find("glass")) {
				if(!glass->IsObject()) return ctx.Fail("glass must be an object");
				// Reject unknown keys: a typo such as "droplets" was previously ignored,
				// so the layer silently rendered different art than the author asked for.
				for(const auto& member:glass->AsObject())
					if(member.first!="tintStrength"&&member.first!="rainStrength"&&member.first!="refractionPixels"&&
					   member.first!="dropletsMap"&&member.first!="rivuletsMap"&&member.first!="neutralTintDuringNightVision")
						return ctx.Fail("unknown glass field \""+member.first+"\"");
				if(!BooleanFields(*glass,{"neutralTintDuringNightVision"},ctx))return false;
				out.glass.enabled=true;
				out.glass.neutralTintDuringNightVision=glass->GetBool("neutralTintDuringNightVision",false);
				for(const auto* field:{"tintStrength","rainStrength","refractionPixels"})
					if(const auto* v=glass->Find(field);v && (!v->IsNumber() || !std::isfinite(v->AsFloat())))
						return ctx.Fail("glass fields must be finite numbers");
				out.glass.tintStrength=std::clamp(glass->GetFloat("tintStrength",.22f),0.f,1.f);
				out.glass.rainStrength=std::clamp(glass->GetFloat("rainStrength",1),0.f,1.f);
				out.glass.refractionPixels=std::clamp(glass->GetFloat("refractionPixels",3),0.f,8.f);
				for(const auto* key:{"dropletsMap","rivuletsMap"})if(const auto* v=glass->Find(key);v && (!v->IsString() || !SafeText(v->AsString(),1024)))
					return ctx.Fail(std::string(key)+" must be a bounded string without control characters");
				out.glass.dropletsMap=glass->GetString("dropletsMap");
				out.glass.rivuletsMap=glass->GetString("rivuletsMap");
				if(out.glass.dropletsMap.empty()!=out.glass.rivuletsMap.empty())
					return ctx.Fail("glass dropletsMap and rivuletsMap must be supplied together");
			}
			if (out.texture.empty()) {
				return ctx.Fail("layer is missing \"texture\"");
			}

			const std::string anchor = node.GetString("anchor", "fill");
			if (!ParseAnchor(anchor, out.anchor)) {
				return ctx.Fail("unknown anchor \"" + anchor + "\"");
			}

			const std::string blend = node.GetString("blend", "normal");
			if (!ParseBlend(blend, out.blend)) {
				return ctx.Fail("unknown blend \"" + blend + "\"");
			}

			out.depth = node.GetFloat("depth", 1.0f);
			// Depth is a parallax multiplier. Negative depth would move the layer
			// against the camera, which is never wanted, so clamp.
			out.depth = std::clamp(out.depth, 0.0f, 4.0f);

			out.opacity = std::clamp(node.GetFloat("opacity", 1.0f), 0.0f, 1.0f);
			out.scriptTint = node.GetBool("scriptTint", false);
			out.lighting = node.GetBool("lighting", false);
			if (const auto* visibility = node.Find("sceneVisibility")) {
				if (visibility->IsBool()) out.sceneVisibility = visibility->AsBool();
				else if (visibility->IsObject()) {
					if (!OnlyFields(*visibility,{"minimumCoverage","shadowAttenuation"},ctx,"sceneVisibility") ||
						!NumericFields(*visibility,{"minimumCoverage","shadowAttenuation"},ctx)) return false;
					out.sceneVisibility = true;
					out.sceneMinimumCoverage = visibility->GetFloat("minimumCoverage", .25f);
					if (out.sceneMinimumCoverage < 0 || out.sceneMinimumCoverage > 1)
						return ctx.Fail("sceneVisibility minimumCoverage must be in [0,1]");
					out.sceneShadowAttenuation = visibility->GetFloat("shadowAttenuation", 0.f);
					if (out.sceneShadowAttenuation < 0 || out.sceneShadowAttenuation > 1)
						return ctx.Fail("sceneVisibility shadowAttenuation must be in [0,1]");
				} else return ctx.Fail("sceneVisibility must be boolean or object");
			}
			out.oversized = node.GetBool("oversized", true);
			if(const auto* visibility=node.Find("directionalVisibility")) {
				if(!visibility->IsObject())return ctx.Fail("directionalVisibility must be an object");
				const auto encoding=visibility->GetString("encoding");
				if(encoding!="interval-atlas-v1" && encoding!="height-atlas-v1")
					return ctx.Fail("directionalVisibility requires encoding interval-atlas-v1 or height-atlas-v1");
				out.directionalVisibility.heightShadow=encoding=="height-atlas-v1";
				if(out.directionalVisibility.heightShadow) {
					const auto* size=visibility->Find("sourceSizeMetres");
					if(!size || !size->IsArray() || size->AsArray().size()!=2)return ctx.Fail("height shadows require two sourceSizeMetres values");
					for(unsigned i=0;i<2;++i) {
						if(!size->AsArray()[i].IsNumber())return ctx.Fail("height source size must be numeric");
						auto value=size->AsArray()[i].AsFloat();
						if(!std::isfinite(value)||value<.001f||value>10.f)return ctx.Fail("height source size outside .001..10 metres");
						out.directionalVisibility.sourceSizeMetres[i]=value;
					}
					for(const auto* name:{"heightRangeMetres","traceDistanceMetres"}) {
						const auto* field=visibility->Find(name);
						if(!field||!field->IsNumber())return ctx.Fail("height range and trace distance must be explicit numbers");
						auto value=field->AsFloat();
						if(!std::isfinite(value)||value<.0001f||value>1.f)return ctx.Fail("height range/distance outside .0001..1 metre");
						if(std::string(name)=="heightRangeMetres")out.directionalVisibility.heightRangeMetres=value;
						else out.directionalVisibility.traceDistanceMetres=value;
					}
					if(visibility->Find("roi"))return ctx.Fail("height shadows use the complete source UV domain, not ROI");
				} else {
				const auto* roi=visibility->Find("roi");
				if(!roi || !roi->IsArray() || roi->AsArray().size()!=4)return ctx.Fail("directionalVisibility requires four ROI coordinates");
				for(unsigned i=0;i<4;++i) {
					if(!roi->AsArray()[i].IsNumber())return ctx.Fail("directionalVisibility ROI must be numeric");
					out.directionalVisibility.roi[i]=roi->AsArray()[i].AsFloat();
				}
				}
				if(!DirectionalVisibilityROIValid(out.directionalVisibility.roi) || out.materialMap.empty() || !out.lighting || out.glass.enabled)
					return ctx.Fail("directionalVisibility requires bounded ordered ROI and a lit non-glass material map");
				out.directionalVisibility.enabled=true;
			}
			if(out.glass.enabled && (out.breath || out.lighting || !out.normalMap.empty() || !out.materialMap.empty() || out.blend!=Blend::Normal))
				return ctx.Fail("glass requires a dedicated unlit normal-blend aperture layer, not breath/material lighting");
			if(const auto* glow=node.Find("nightVisionGlow")) {
				if(!glow->IsObject() || !NumericFields(*glow,{"strength","radius","specular"},ctx))
					return ctx.Fail("nightVisionGlow must be an object with finite numeric fields");
				auto& config=out.nightVisionGlow;
				config.strength=glow->GetFloat("strength",.75f);
				config.radius=glow->GetFloat("radius",.35f);
				config.specular=glow->GetFloat("specular",.03f);
				if(config.strength<0.f || config.strength>4.f || config.radius<.02f || config.radius>1.f ||
					config.specular<0.f || config.specular>.15f)
					return ctx.Fail("nightVisionGlow requires strength 0..4, radius .02..1, specular 0...15");
				if(const auto* centers=glow->Find("sourceCenters")) {
					if(!centers->IsArray() || centers->AsArray().size()!=2)
						return ctx.Fail("nightVisionGlow sourceCenters requires two UV pairs");
					for(unsigned i=0;i<2;++i) {
						const auto& pair=centers->AsArray()[i];
						if(!pair.IsArray() || pair.AsArray().size()!=2)return ctx.Fail("nightVisionGlow sourceCenters requires two UV pairs");
						for(unsigned j=0;j<2;++j) {
							const auto& value=pair.AsArray()[j];
							if(!value.IsNumber() || !std::isfinite(value.AsFloat()) || value.AsFloat()<0.f || value.AsFloat()>1.f)
								return ctx.Fail("nightVisionGlow sourceCenters must be finite UVs in 0..1");
							config.sourceCenters[i][j]=value.AsFloat();
						}
					}
				}
				if(!out.lighting || out.normalMap.empty() || out.materialMap.empty() || out.glass.enabled || out.breath || out.blend!=Blend::Normal)
					return ctx.Fail("nightVisionGlow requires a lit normal/material layer, not glass, breath or additive artwork");
			}
			if(const auto* halo=node.Find("nightVisionHalation")) {
				if(!halo->IsObject() || !NumericFields(*halo,{"strength","radius","threshold","knee"},ctx))
					return ctx.Fail("nightVisionHalation requires finite numeric fields");
				for(const auto& [key,value]:halo->AsObject()) {
					if(key!="strength" && key!="radius" && key!="threshold" && key!="knee")return ctx.Fail("unknown nightVisionHalation field");
				}
				auto& h=out.nightVisionHalation;
				h.strength=halo->GetFloat("strength",.25f);h.radius=halo->GetFloat("radius",.018f);
				h.threshold=halo->GetFloat("threshold",.2f);h.knee=halo->GetFloat("knee",.06f);
				if(!out.glass.enabled || h.strength<0 || h.strength>2 || h.radius<.002f || h.radius>.06f ||
					h.threshold<0 || h.threshold>1 || h.knee<.001f || h.knee>.5f)
					return ctx.Fail("nightVisionHalation requires glass, strength 0..2, radius .002...06, threshold 0..1, knee .001...5");
			}
			if(const auto* blood=node.Find("blood")) {
				if(!blood->IsObject() || !NumericFields(*blood,{"maxOpacity","threshold"},ctx))
					return ctx.Fail("blood requires finite numeric fields");
				for(const auto& [key,value]:blood->AsObject()) {
					if(key!="maxOpacity" && key!="threshold" && key!="flow" && key!="flowSpeed" && key!="flowMap" && key!="flowMask" && key!="varyPlacement" && key!="impactStamps" && key!="color")
						return ctx.Fail("unknown blood field");
				}
				auto& b=out.blood;
				b.enabled=true;
				b.maxOpacity=blood->GetFloat("maxOpacity",.75f);
				b.threshold=blood->GetFloat("threshold",.03f);
				if(out.glass.enabled || out.blend!=Blend::Normal || out.breath)
					return ctx.Fail("blood requires ordinary normal-blend artwork, not glass or breath");
				if(b.maxOpacity<=0 || b.maxOpacity>1 || b.threshold<0 || b.threshold>=b.maxOpacity)
					return ctx.Fail("blood requires maxOpacity 0..1 and threshold below it");
				if(const auto* flow=blood->Find("flow")) {
					if(!flow->IsBool())return ctx.Fail("blood flow must be a boolean");
					b.flow=flow->AsBool();
				}
				if(const auto* variation=blood->Find("varyPlacement")) {
					if(!variation->IsBool())return ctx.Fail("blood varyPlacement must be boolean");
					b.varyPlacement=variation->AsBool();
					if(b.varyPlacement&&!b.flow)return ctx.Fail("blood varyPlacement requires flow");
				}
				if(const auto* stamps=blood->Find("impactStamps")) {
					if(!stamps->IsBool())return ctx.Fail("blood impactStamps must be boolean");
					b.impactStamps=stamps->AsBool();
					if(b.impactStamps&&(!b.flow||b.varyPlacement))return ctx.Fail("blood impactStamps requires flow and excludes episode variation");
				}
				if(const auto* mask=blood->Find("flowMask")) {
					if(!mask->IsString()||mask->AsString().empty())return ctx.Fail("blood flowMask must be a path");
					b.flowMask=mask->AsString();
					if(!b.flow)return ctx.Fail("blood flowMask requires flow");
				}
				if(const auto* map=blood->Find("flowMap")) {
					if(!map->IsString()||map->AsString().empty())return ctx.Fail("blood flowMap must be a path");
					b.flowMap=map->AsString();
					if(!b.flow)return ctx.Fail("blood flowMap requires flow");
				}
				if(const auto* colour=blood->Find("color")) {
					if(!colour->IsArray()||colour->AsArray().size()!=3)return ctx.Fail("blood color requires three numbers");
					for(unsigned c=0;c<3;++c) {
						const auto& value=colour->AsArray()[c];
						if(!value.IsNumber()||!std::isfinite(value.AsFloat())||value.AsFloat()<0.f||value.AsFloat()>1.f)
							return ctx.Fail("blood color must be finite in 0..1");
						b.color[c]=value.AsFloat();
					}
				}
				if(b.impactStamps&&(b.flowMap.empty()||b.flowMask.empty()))return ctx.Fail("blood impactStamps requires flowMap and flowMask atlases");
				if(b.flow && (out.lighting || !out.normalMap.empty()))return ctx.Fail("blood flow requires unlit artwork");
				b.flowSpeed=blood->GetFloat("flowSpeed",1.f);
				if(!(b.flowSpeed>=0.f && b.flowSpeed<=4.f))
					return ctx.Fail("blood flowSpeed must be 0..4");
			}
			if (out.sceneVisibility && (out.glass.enabled || !out.normalMap.empty() || out.breath || out.blood.enabled || out.blend != Blend::Normal))
				return ctx.Fail("sceneVisibility requires ordinary normal-blend artwork without glass, normals, breath or blood");
			if (const auto* timeline = node.Find("opacityTimeline")) {
				if (!timeline->IsObject()) return ctx.Fail("opacityTimeline must be an object");
				const auto* keys = timeline->Find("keys");
				if (!keys || !keys->IsArray() || keys->AsArray().empty() || keys->AsArray().size() > 128)
					return ctx.Fail("opacityTimeline requires 1..128 keyframes");
				if(!BooleanFields(*timeline,{"loop"},ctx))return false;
				out.opacityTimeline.loop = timeline->GetBool("loop", false);
				const auto easing = timeline->GetString("easing", "smooth");
				if (easing != "smooth" && easing != "linear") return ctx.Fail("unknown timeline easing");
				out.opacityTimeline.smooth = easing == "smooth";
				float previous = -1.0f;
				for (const auto& key : keys->AsArray()) {
					if (!key.IsObject() || !key.Find("time") || !key.Find("value") ||
						!key.Find("time")->IsNumber() || !key.Find("value")->IsNumber())
						return ctx.Fail("timeline key requires numeric time and value");
					const float time = key.GetFloat("time", -1);
					const float value = key.GetFloat("value", 1);
					if (!std::isfinite(time) || time < 0 || time > 3600 || time <= previous || !std::isfinite(value))
						return ctx.Fail("timeline times must be finite, increasing and within 0..3600 seconds");
					if (out.opacityTimeline.keys.empty() && time != 0)
						return ctx.Fail("timeline first key must start at zero");
					out.opacityTimeline.keys.push_back({time, std::clamp(value, 0.0f, 1.0f)});
					previous = time;
				}
				if (out.opacityTimeline.loop && previous <= 0)
					return ctx.Fail("looping timeline needs positive duration");
			}

			return true;
		}
	}

	// Folds the root `features` block into the layers that implement each feature.
	// Only declared blocks participate, so definitions that still carry per-layer
	// blocks keep their exact behaviour during migration.
	void ApplyFeatures(const Features& features, std::vector<Layer>& layers)
	{
		if(!features.declared)return;
		// A feature block names the artwork it wants to change. Omitting a path must
		// not silently replace what the layer already authored, otherwise adding a
		// `features` block would rewrite every layer's art to the framework default.
		auto pick=[](const std::string& requested,const char* frameworkDefault,std::string& current) {
			if(!requested.empty())current=FrameworkAsset(requested,frameworkDefault);
			else if(current.empty()&&frameworkDefault&&*frameworkDefault)current=frameworkDefault;
		};
		for(auto& layer:layers) {
			if(layer.glass.enabled) {
				if(!features.rain)layer.glass.rainStrength=0.f;
				else {
					layer.glass.rainStrength*=features.rainStrength;
					pick(features.rainDroplets,kDefaultRainDroplets,layer.glass.dropletsMap);
					pick(features.rainRivulets,kDefaultRainRivulets,layer.glass.rivuletsMap);
				}
			}
			if(layer.breath) {
				if(!features.breathing)layer.breath=false;
				else {
					layer.breathMaxOpacity=features.breathMaxOpacity;
					if(!features.breathFilm.empty()&&features.breathFilm!="@default")layer.texture=features.breathFilm;
				}
			}
			if(layer.blood.enabled) {
				if(!features.blood)layer.blood.enabled=false;
				else {
					pick(features.bloodStamps,kDefaultBloodStamps,layer.texture);
					if(layer.blood.flow)pick(features.bloodWet,kDefaultBloodWet,layer.blood.flowMask);
				}
			}
			if(layer.nightVisionGlow.strength>0.f && !features.nightVision) {
				layer.nightVisionGlow.strength=0.f;
				layer.nightVisionHalation.strength=0.f;
			}
		}
	}

	bool ParseOverlay(const std::string& text, OverlayDefinition& out, std::string& error)
	{
		error.clear();
		out = OverlayDefinition{};

		std::string jsonError;
		const json::Value root = json::Value::Parse(text, jsonError);
		if (!jsonError.empty()) {
			error = jsonError;
			return false;
		}
		if (!root.IsObject()) {
			error = "root is not an object";
			return false;
		}

		ParseContext ctx{ error };

		if(const auto* version=root.Find("schemaVersion");version && (!version->IsNumber() || version->AsDouble()!=1))return ctx.Fail("unsupported schemaVersion; only version 1 is supported");
		if(const auto* name=root.Find("name");name && (!name->IsString() || !SafeText(name->AsString(),256)))return ctx.Fail("name must be a bounded string without control characters");
		out.name = root.GetString("name");
		if(const auto* tone=root.Find("nightVisionTone")) {
			if(!tone->IsString() || (tone->AsString()!="legacy" && tone->AsString()!="reference"))
				return ctx.Fail("nightVisionTone must be legacy or reference");
			out.referenceNightVisionTone=tone->AsString()=="reference";
		}

		if (const auto* match = root.Find("match")) {
			if(!match->IsObject())return ctx.Fail("match must be an object");
			for(const auto* key:{"keyword","form","modelPath"})if(const auto* v=match->Find(key);v && (!v->IsString() || !SafeText(v->AsString(),1024)))return ctx.Fail("match fields must be bounded strings without controls");
			out.match.keyword = match->GetString("keyword");
			out.match.form = match->GetString("form");
			out.match.modelPath = match->GetString("modelPath");
		}

		if (const auto* when = root.Find("when")) {
			if(!when->IsObject())return ctx.Fail("when must be an object");
			if(!BooleanFields(*when,{"firstPerson","thirdPerson"},ctx) || !StringArray(*when,"hideIn",out.when.hideIn,ctx))return false;
			out.when.firstPerson = when->GetBool("firstPerson", true);
			out.when.thirdPerson = when->GetBool("thirdPerson", false);

		}

		// Declarative gating. `trigger` supersedes the legacy firstPerson/
		// thirdPerson pair; both spellings write the same compiled predicate so
		// existing definitions keep working during migration.
		if (const auto* trigger = root.Find("trigger")) {
			if(!trigger->IsObject())return ctx.Fail("trigger must be an object");
			if(!OnlyFields(*trigger,{"showWhen","hideWhen","autoStart","fade","worn"},ctx,"trigger"))return false;
			if(!BooleanFields(*trigger,{"autoStart"},ctx))return false;
			std::vector<std::string> showWhen, hideWhen;
			if(!StringArray(*trigger,"showWhen",showWhen,ctx) || !StringArray(*trigger,"hideWhen",hideWhen,ctx))return false;
			std::string triggerError;
			auto compiled = CompileTrigger(showWhen, hideWhen, triggerError);
			if(!triggerError.empty())return ctx.Fail(triggerError);
			compiled.autoStart = trigger->GetBool("autoStart", false);
			if(const auto* fade = trigger->Find("fade")) {
				if(!fade->IsObject())return ctx.Fail("trigger.fade must be an object");
				// Split so the specific unknown-field message survives the generic one.
				if(!OnlyFields(*fade,{"in","out"},ctx,"trigger.fade"))return false;
				if(!NumericFields(*fade,{"in","out"},ctx))return ctx.Fail("trigger.fade requires numeric in and out");
				compiled.fadeIn = fade->GetFloat("in", 0.0f);
				compiled.fadeOut = fade->GetFloat("out", 0.0f);
				if(!std::isfinite(compiled.fadeIn) || !std::isfinite(compiled.fadeOut) ||
					compiled.fadeIn < 0.f || compiled.fadeOut < 0.f || compiled.fadeIn > 5.f || compiled.fadeOut > 5.f)
					return ctx.Fail("trigger.fade seconds must be finite within 0..5");
			}
			if(const auto* worn = trigger->Find("worn")) {
				if(!worn->IsObject())return ctx.Fail("trigger.worn must be an object");
				if(!OnlyFields(*worn,{"slots","forms","keyword"},ctx,"trigger.worn"))return false;
				compiled.usesWorn = true;
				if(const auto* slots = worn->Find("slots")) {
					if(!slots->IsArray() || slots->AsArray().empty() || slots->AsArray().size() > 32)
						return ctx.Fail("trigger.worn.slots must be a non-empty array of at most 32 slots");
					for(const auto& slot : slots->AsArray()) {
						if(!slot.IsNumber() || slot.AsDouble() < 0 || slot.AsDouble() > 63 ||
							slot.AsDouble() != std::floor(slot.AsDouble()))
							return ctx.Fail("trigger.worn.slots entries must be integers within 0..63");
						out.when.wornSlots.push_back(static_cast<unsigned>(slot.AsDouble()));
					}
				}
				if(!StringArray(*worn,"forms",out.when.wornForms,ctx))return false;
				if(const auto* keyword = worn->Find("keyword")) {
					if(!keyword->IsString() || !SafeText(keyword->AsString(),256))return ctx.Fail("trigger.worn.keyword must be a bounded string");
					out.when.wornKeyword = keyword->AsString();
				}
				if(out.when.wornSlots.empty() && out.when.wornForms.empty() && out.when.wornKeyword.empty())
					return ctx.Fail("trigger.worn requires slots, forms or keyword");
			}
			out.when.hasTrigger = true;
			out.when.trigger = compiled;
			// Mirror into the legacy flags so existing render paths keep their meaning.
			out.when.firstPerson = (compiled.showCamera & 1u) != 0;
			out.when.thirdPerson = (compiled.showCamera & 2u) != 0;
		}

		// Feature enablement. Content is framework-owned unless overridden; the
		// per-layer blocks remain accepted and are folded in below.
		if (const auto* features = root.Find("features")) {
			if(!features->IsObject())return ctx.Fail("features must be an object");
			out.features.declared = true;
			struct Flag { const char* key; bool* target; };
			for(const auto flag : { Flag{"rain",&out.features.rain}, Flag{"breathing",&out.features.breathing},
				Flag{"blood",&out.features.blood}, Flag{"nightVision",&out.features.nightVision} }) {
				if(const auto* node = features->Find(flag.key)) {
					if(!node->IsObject())return ctx.Fail(std::string("features.")+flag.key+" must be an object");
					if(!BooleanFields(*node,{"enabled"},ctx))return false;
					*flag.target = node->GetBool("enabled", true);
				}
			}
			if(const auto* rain = features->Find("rain")) {
				if(!NumericFields(*rain,{"strength"},ctx))return false;
				out.features.rainStrength = rain->GetFloat("strength", 1.0f);
				if(!std::isfinite(out.features.rainStrength) || out.features.rainStrength < 0.f || out.features.rainStrength > 4.f)
					return ctx.Fail("features.rain.strength must be finite within 0..4");
				out.features.rainDroplets = rain->GetString("droplets");
				out.features.rainRivulets = rain->GetString("rivulets");
			}
			if(const auto* breathing = features->Find("breathing")) {
				if(!NumericFields(*breathing,{"maxOpacity"},ctx))return false;
				out.features.breathMaxOpacity = breathing->GetFloat("maxOpacity", 0.12f);
				if(!std::isfinite(out.features.breathMaxOpacity) || out.features.breathMaxOpacity < 0.f || out.features.breathMaxOpacity > 1.f)
					return ctx.Fail("features.breathing.maxOpacity must be finite within 0..1");
				out.features.breathFilm = breathing->GetString("film");
			}
			if(const auto* blood = features->Find("blood")) {
				if(!NumericFields(*blood,{"maxOpacity","threshold","flow"},ctx))return false;
				out.features.bloodStamps = blood->GetString("stamps");
				out.features.bloodWet = blood->GetString("wet");
			}
		}

		if (const auto* keys = root.Find("intentKeys")) {
			if(!keys->IsObject() || keys->AsObject().size() > 32)return ctx.Fail("intentKeys must be an object of at most 32 declared keys");
			for(const auto& [key, node] : keys->AsObject()) {
				if(key.empty() || !SafeText(key,64))return ctx.Fail("intentKeys names must be bounded, printable strings");
				// "hidden" and "worn" are framework policy; declaring them would be
				// shadowed by the built-in handling, so it is an authoring error.
				if(key=="hidden" || key=="worn")return ctx.Fail("intentKeys " + key + " is a built-in key and cannot be declared");
				if(!node.IsObject())return ctx.Fail("intentKeys." + key + " must be an object");
				if(!OnlyFields(node,{"type","range"},ctx,("intentKeys."+key).c_str()))return false;
				IntentKey intent;
				const auto* type = node.Find("type");
				if(!type || !type->IsString())return ctx.Fail("intentKeys." + key + " requires a type of bool or number");
				if(type->AsString()=="bool")intent.type=IntentKey::Type::Boolean;
				else if(type->AsString()=="number")intent.type=IntentKey::Type::Number;
				else return ctx.Fail("intentKeys." + key + " type must be bool or number");
				if(const auto* range = node.Find("range")) {
					if(!range->IsArray() || range->AsArray().size()!=2 || !range->AsArray()[0].IsNumber() || !range->AsArray()[1].IsNumber())
						return ctx.Fail("intentKeys." + key + " range must be two numbers");
					intent.minimum = range->AsArray()[0].AsFloat();
					intent.maximum = range->AsArray()[1].AsFloat();
					if(!std::isfinite(intent.minimum) || !std::isfinite(intent.maximum) || intent.minimum >= intent.maximum)
						return ctx.Fail("intentKeys." + key + " range must be finite and increasing");
				}
				out.intentKeys[key] = intent;
			}
		}

		if (const auto* projection = root.Find("projection")) {
			if(!projection->IsObject())return ctx.Fail("projection must be an object");
			const auto* reference=projection->Find("referenceHorizontalFov");
			if(!reference || !reference->IsNumber() || !std::isfinite(reference->AsFloat()) ||
				reference->AsFloat()<20.f || reference->AsFloat()>160.f)
				return ctx.Fail("projection requires referenceHorizontalFov within 20..160 degrees");
			out.referenceHorizontalFov=reference->AsFloat();
		}

		if (const auto* env = root.Find("environmentLighting")) {
			if (!env->IsObject()) return ctx.Fail("environmentLighting must be an object");
			auto& config = out.environmentLighting;
			if (const auto* enabled = env->Find("enabled")) {
				if (!enabled->IsBool()) return ctx.Fail("environmentLighting enabled must be boolean");
				config.enabled = enabled->AsBool();
			}
			if (const auto* source = env->Find("source"); source && (!source->IsString() || source->AsString() != "actor"))
				return ctx.Fail("environmentLighting source must be actor");
			const auto* dark = env->Find("rawDark");
			const auto* bright = env->Find("rawBright");
			if (dark || bright || config.enabled) {
				if (!dark || !bright || !dark->IsNumber() || !bright->IsNumber())
					return ctx.Fail("environmentLighting requires numeric rawDark and rawBright");
				config.rawDark = dark->AsFloat(); config.rawBright = bright->AsFloat();
				if (!std::isfinite(config.rawDark) || !std::isfinite(config.rawBright) ||
					config.rawDark < 0 || config.rawBright <= config.rawDark)
					return ctx.Fail("environmentLighting requires 0 <= rawDark < rawBright, finite");
				config.configured = true;
			}
			auto scalar = [&](const char* key, float& target, float lo, float hi) {
				if (const auto* v = env->Find(key)) {
					if (!v->IsNumber() || !std::isfinite(v->AsFloat()))
						return ctx.Fail(std::string("environmentLighting ") + key + " must be finite numeric");
					target = std::clamp(v->AsFloat(),lo,hi);
				}
				return true;
			};
			if (!scalar("minGain",config.minGain,0,4) || !scalar("maxGain",config.maxGain,0,4) ||
				!scalar("fallbackGain",config.fallbackGain,0,4) || !scalar("adaptation",config.adaptation,.05f,10)) return false;
			if (config.maxGain < config.minGain) return ctx.Fail("environmentLighting maxGain must be >= minGain");
		}

		if (const auto* rig = root.Find("interiorLighting")) {
			if (!rig->IsObject()) return ctx.Fail("interiorLighting must be an object");
			if (!ParseLightVector(*rig, "ambient", out.interiorLighting.ambient, false, ctx)) return false;
			if (const auto* lights = rig->Find("lights")) {
				if (!lights->IsArray() || lights->AsArray().size() != 2)
					return ctx.Fail("interiorLighting lights requires exactly two light objects");
				for (int i=0; i<2; ++i) {
					const auto& light = lights->AsArray()[i];
					if (!light.IsObject()) return ctx.Fail("interior light must be an object");
					if (!ParseLightVector(light, "direction", out.interiorLighting.lights[i].direction, true, ctx) ||
						!ParseLightVector(light, "color", out.interiorLighting.lights[i].color, false, ctx)) return false;
				}
			}
		}

		if (const auto* motion = root.Find("motion"))
			if(!ParseMotion(*motion,out.motion,ctx))return false;

		if (const auto* groups = root.Find("motionGroups")) {
			if (!groups->IsObject() || groups->AsObject().size() > 16)
				return ctx.Fail("motionGroups must be an object with at most 16 entries");
			for (const auto& [name, node] : groups->AsObject()) {
				if (name.empty() || !SafeText(name,128) || !node.IsObject())
					return ctx.Fail("motionGroups requires nonempty names and object profiles");
				auto profile=out.motion;
				if(!ParseMotion(node,profile,ctx))return false;
				out.motionGroups.emplace(name, profile);
			}
		}

		if(!StringArray(root,"effects",out.effects,ctx))return false;

		const auto* layers = root.Find("layers");
		if (!layers || !layers->IsArray()) {
			error = "missing \"layers\" array";
			return false;
		}

		if(layers->AsArray().size()>kMaxDefinitionLayers)return ctx.Fail("definition exceeds 32 layers");
		for (const auto& node : layers->AsArray()) {
			if (!node.IsObject()) {
				error = "\"layers\" must contain objects";
				return false;
			}
			Layer layer;
			if (!ParseLayer(node, layer, ctx)) {
				return false;
			}
			if(layer.glass.enabled && !out.layers.empty())
				return ctx.Fail("glass must be the first layer; only one glass composite per definition");
			if (!layer.motionGroup.empty() && !out.motionGroups.contains(layer.motionGroup))
				return ctx.Fail("unknown motionGroup \"" + layer.motionGroup + "\"");
			out.layers.push_back(std::move(layer));
		}

		if (out.layers.empty()) {
			error = "\"layers\" is empty";
			return false;
		}

		for(const auto& layer:out.layers)
			if(layer.nightVisionGlow.strength>0.f && !out.layers.front().glass.enabled)
				return ctx.Fail("nightVisionGlow requires this definition's first layer to be glass");

		ApplyFeatures(out.features, out.layers);
		return true;
	}
}
