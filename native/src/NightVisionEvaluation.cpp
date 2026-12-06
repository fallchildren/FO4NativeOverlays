#include "NightVisionEvaluation.h"
#include "Settings.h"

#if defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
namespace ovl {
void InstallNightVisionEvaluationProbe() {}
void TickNightVisionEvaluationProbe() {}
void ResetNightVisionEvaluationProbe(bool) {}
bool ReadNVReplacementState(double, NVReplacementState& out) { out={};return false; }
void MarkNVReplacementDrawn(double, const NVReplacementState&) {}
void RevokeNVReplacementDrawn() {}
void SetNVReplacementRequested(bool) {}
bool NVReplacementRequested() { return false; }
int NVReplacementMode() { return 0; }
bool NVSuppressionActive(double) { return false; }
}
#else
#if !defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
#include "RE/Fallout.h"
#include "REX/LOG.h"
#endif
#include <windows.h>
#include <MinHook.h>
#include <intrin.h>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>

#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
// Only address/layout/source lookup/caller evidence are injected. Real thunks,
// MinHook trampolines, guarded Windows reads, TLS, queue and reset paths execute.
std::uintptr_t TestNVEvalAddress(std::uint64_t id);
bool TestNVEvalLayout();
std::uint32_t TestNVEvalResolve(std::string_view plugin,std::uint32_t local);
bool TestNVEvalCaller(std::uintptr_t address);
double TestNVEvalNow();
#endif

namespace ovl {
namespace {
using EvaluateFn = void (*)(void*,float,float,void*);
using AccumulateFn = void (*)(void*,const float*,const float*,const float*,float);
EvaluateFn originalEvaluate{};
AccumulateFn originalAccumulate{};
std::atomic<bool> enabled{false}, installed{false}, sessionAllowed{true};
std::atomic<std::uint64_t> generation{1}, sequence{}, uiSeen{};
std::atomic<std::uint64_t> evaluations{}, recognized{}, merges{}, captured{}, rejected{}, dropped{}, callerMismatch{};
struct Identity { std::string plugin; std::uint32_t local{}, runtime{}; };
// Immutable after installation; read-only in hook callbacks.
std::array<Identity,kNVEvalMaxSources> identities;
std::size_t identityCount{};
std::uintptr_t stateAddress{}, expectedMergeCaller{}, imageBase{};
std::mutex queueMutex, tickMutex;
std::array<NVEvalSample,kNVEvalQueueSize> queue;
std::array<double,kNVEvalMaxSources> nextSample{};
std::size_t queueHead{}, queueCount{};
bool installationAttempted{};
std::atomic<double> nextControl{};
std::atomic<bool> replacementRequested{};
std::atomic<double> replacementDrawnUntil{};
std::atomic<int> replacementMode{};
std::atomic<std::uint64_t> suppressed{};
// Live state is independent of the bounded/rate-limited diagnostic queue.
std::array<NVEvalSample,kNVEvalMaxSources> liveSamples{};
struct DrawAuthorization {
	std::uint64_t generation{};
	std::uint32_t sourceSlot{}, formID{}, threadID{}, frame{};
	std::uintptr_t accumulator{};
	double timestamp{};
};
DrawAuthorization drawn;
std::atomic<bool> liveFault{};
std::array<std::atomic<std::uint64_t>,kNVEvalMaxSources> invalidSequence{};
constexpr double kNVReplacementFreshness=0.35;
constexpr double kNVSuppressionWindow=0.15;
double nextSummary{},nextBudget{};
unsigned logBudget{};
constexpr unsigned kNVLogLinesPerSecond=20;
constexpr const char* sourcesPath=paths::nightVisionSources;

std::uintptr_t Address(std::uint64_t id) {
#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
	return TestNVEvalAddress(id);
#else
	return REL::ID(id).address();
#endif
}
double Now() noexcept {
#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
	return TestNVEvalNow();
#else
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}
bool Read(const void* base,std::size_t offset,void* out,std::size_t size) noexcept {
	const auto start=reinterpret_cast<std::uintptr_t>(base);
	if(start<0x10000 || offset>UINTPTR_MAX-start || !out || !size) return false;
	const auto address=start+offset;
	if(size>UINTPTR_MAX-address) return false;
	__try {
		MEMORY_BASIC_INFORMATION info{};
		if(VirtualQuery(reinterpret_cast<const void*>(address),&info,sizeof(info))!=sizeof(info) ||
			info.State!=MEM_COMMIT || (info.Protect & PAGE_GUARD)) return false;
		const auto access=info.Protect & 0xff;
		if(access!=PAGE_READONLY && access!=PAGE_READWRITE && access!=PAGE_WRITECOPY &&
			access!=PAGE_EXECUTE_READ && access!=PAGE_EXECUTE_READWRITE && access!=PAGE_EXECUTE_WRITECOPY) return false;
		const auto region=reinterpret_cast<std::uintptr_t>(info.BaseAddress);
		if(info.RegionSize>UINTPTR_MAX-region || address+size>region+info.RegionSize) return false;
		std::memcpy(out,reinterpret_cast<const void*>(address),size);
		return true;
	} __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
struct Fingerprint { std::uint64_t id; std::size_t offset; std::string_view hex; };
// Exact .240 ABI/prologue, argument packing, call destination and tint layout.
[[maybe_unused]] constexpr Fingerprint fingerprints[]{
	{2199986,0x00,"488bc44c8948205553574155"},
	{2199986,0x1a,"80792000"},
	{2199986,0x58,"f30f5e7124"},
	{2199986,0x197,"498b8d80020000"},
	{2199986,0x249,"f30f114510"},
	{2199986,0x6e6,"4c8d4d90"},
	{2199986,0x6f0,"4c8d4538"},
	{2199986,0x6fc,"488d55e0"},
	{2199986,0x74e,"f3440f114c2420"},
	{2199986,0x755,"e8d657cd01"},
	{2316613,0x00,"48895c24084889742410574883ec20"},
	{2316613,0x0f,"f30f105c2450"},
	{2316613,0x1c,"498bf9"},
};
bool VerifyLayout() noexcept {
#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
	return TestNVEvalLayout();
#else
	__try {
		for(const auto& f:fingerprints) {
			unsigned char bytes[16]{};
			if(f.hex.size()>sizeof(bytes)*2 || f.hex.size()%2 ||
				!Read(reinterpret_cast<const void*>(Address(f.id)),f.offset,bytes,f.hex.size()/2)) return false;
			for(std::size_t i=0;i<f.hex.size()/2;++i) {
				unsigned value{};
				const auto r=std::from_chars(f.hex.data()+i*2,f.hex.data()+i*2+2,value,16);
				if(r.ec!=std::errc{} || bytes[i]!=value) return false;
			}
		}
		return true;
	} __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
#endif
}
bool ExpectedCaller(std::uintptr_t caller) {
#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
	return TestNVEvalCaller(caller);
#else
	// Do not attribute arbitrary nested accumulator callers to the outer source.
	return caller==expectedMergeCaller;
#endif
}
std::uint32_t CallerRva(std::uintptr_t caller) noexcept {
	return caller>=imageBase && caller-imageBase<=UINT32_MAX ? static_cast<std::uint32_t>(caller-imageBase) : 0;
}
void FrameMarker(std::uint32_t& frame,bool& scene) {
	const auto state=reinterpret_cast<const void*>(stateAddress);
	std::uintptr_t p{};
	Read(state,0x40,&frame,sizeof(frame));
	scene=Read(state,0,&p,sizeof(p)) && p!=0;
}
// TLS is a linked stack of owned, stack-local context. Unknown/nested evaluations
// mask the outer source; never inherit recognition. /EHa unwinds it on engine SEH.
struct Context { NVEvalSample sample; bool recognized{}; Context* previous{}; };
thread_local Context* context{};
struct ContextScope {
	Context& own;
	explicit ContextScope(Context& value) noexcept:own(value) { own.previous=context;context=&own; }
	~ContextScope() { context=own.previous; }
};
bool Identify(void* source,NVEvalSample& sample) noexcept {
	std::uint32_t id{};std::uint8_t type{},anim{};
	if(!Read(source,0x14,&id,sizeof(id)) || !Read(source,0x1a,&type,1) || type!=0x5d) return false;
	for(std::size_t i=0;i<identityCount;++i) if(identities[i].runtime==id) {
		if(!Read(source,0x20,&anim,1) || anim>1 || !Read(source,0x24,&sample.duration,4) ||
			!std::isfinite(sample.duration) || sample.duration<0) return false;
		sample.formID=id;sample.sourceSlot=static_cast<std::uint32_t>(i);sample.animatable=anim!=0;
		return true;
	}
	return false;
}
// Called with queueMutex held. A full diagnostic queue never stalls live NV.
void Publish(const NVEvalSample& sample) noexcept {
	liveSamples[sample.sourceSlot]=sample;
	liveFault.store(false,std::memory_order_release);
	if(!GetRuntimeSettings().diagnostics) return;
	if(sample.timestamp<nextSample[sample.sourceSlot]) return;
	nextSample[sample.sourceSlot]=sample.timestamp+.1;
	if(queueCount==queue.size()) { ++dropped;return; }
	queue[(queueHead+queueCount)%queue.size()]=sample;
	++queueCount;++captured;
}
bool ValidLiveSample(const NVEvalSample& sample, double now) {
	if(!(enabled.load() && sessionAllowed.load() && sample.generation==generation.load() &&
		sample.sequence && sample.sourceSlot<identityCount && sample.sequence>invalidSequence[sample.sourceSlot].load() &&
		sample.formID==identities[sample.sourceSlot].runtime &&
		sample.scene && sample.entryFrame==sample.mergeFrame && sample.accumulator && NVEvalFinite(sample) &&
		std::isfinite(now) && now>=sample.timestamp && now-sample.timestamp<=kNVReplacementFreshness)) return false;
	for(unsigned lane:{9u,10u,11u})
		if(!std::isfinite(1.f+sample.mergeStrength*(sample.mult[lane]+sample.add[lane]-1.f))) return false;
	return true;
}
void EvaluateHook(void* source,float age,float strength,void* target) {
	const auto epoch=generation.load();
	if(!enabled.load(std::memory_order_acquire)) { originalEvaluate(source,age,strength,target);return; }
	++evaluations;
	Context own{};
	own.sample.depth=context ? context->sample.depth+1 : 1;
	own.sample.generation=epoch;
	own.sample.age=age;own.sample.strength=strength;own.sample.target=target!=nullptr;
	own.sample.evalCallerRva=CallerRva(reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
	own.sample.sequence=++sequence;own.sample.uiSeen=uiSeen.load();
	own.sample.threadID=GetCurrentThreadId();
	if(own.sample.depth<=8) own.recognized=Identify(source,own.sample);
	if(own.recognized) { ++recognized;FrameMarker(own.sample.entryFrame,own.sample.scene); }
	ContextScope scope(own);
	// No catch around the engine call, no modified arguments or skipped callers.
	originalEvaluate(source,age,strength,target);
}
void AccumulateHook(void* manager,const float* mult,const float* add,const float* mod,float strength) {
	const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
	bool withhold=false;
	if(enabled.load(std::memory_order_acquire)) {
		++merges;
		if(context && context->recognized) {
			if(ExpectedCaller(caller)) {
				auto sample=context->sample;
				sample.timestamp=Now();sample.mergeStrength=strength;sample.mergeCallerRva=CallerRva(caller);
				sample.accumulator=reinterpret_cast<std::uintptr_t>(manager);
				bool mergeScene{};FrameMarker(sample.mergeFrame,mergeScene);sample.scene=sample.scene && mergeScene;
				const bool readable=Read(mult,0,sample.mult.data(),sizeof(sample.mult)) &&
					Read(add,0,sample.add.data(),sizeof(sample.add)) && Read(mod,0,sample.mod.data(),sizeof(sample.mod));
				std::unique_lock lock(queueMutex,std::try_to_lock);
				if(!readable || !lock.owns_lock() || !ValidLiveSample(sample,sample.timestamp)) {
					++rejected;liveFault.store(true,std::memory_order_release);
					invalidSequence[sample.sourceSlot].store(sample.sequence,std::memory_order_release);
					replacementDrawnUntil.store(0,std::memory_order_release);
					if(lock.owns_lock()) liveSamples[sample.sourceSlot]={};
				} else {
					withhold=replacementRequested.load() && !liveFault.load() &&
						drawn.generation==sample.generation && drawn.sourceSlot==sample.sourceSlot &&
						drawn.formID==sample.formID && drawn.threadID==sample.threadID &&
						drawn.accumulator==sample.accumulator &&
						std::uint32_t(sample.mergeFrame-drawn.frame)<=2 &&
						sample.timestamp>=drawn.timestamp && sample.timestamp<=replacementDrawnUntil.load();
					sample.suppressed=withhold;
					Publish(sample);
				}
			} else ++callerMismatch;
		}
	}
	if(withhold) { ++suppressed;return; }
	// Unknown/additional sources, invalid payloads and expired/revoked proofs
	// always retain the engine's original contribution, exactly once.
	originalAccumulate(manager,mult,add,mod,strength);
}
std::size_t Drain(NVEvalSample* out,std::size_t capacity) {
	std::scoped_lock lock(queueMutex);
	const auto count=std::min(capacity,queueCount);
	for(std::size_t i=0;i<count;++i) out[i]=queue[(queueHead+i)%queue.size()];
	queueHead=(queueHead+count)%queue.size();queueCount-=count;
	return count;
}
void SetEnabled(bool value) {
	std::scoped_lock lock(queueMutex);
	value=value && installed.load() && sessionAllowed.load();
	if(enabled.load()==value && value) return;
	enabled.store(false,std::memory_order_release);
	++generation;queueHead=queueCount=0;nextSample.fill(0);
	liveSamples={};drawn={};liveFault.store(false);
	for(auto& invalid:invalidSequence) invalid.store(0);
	replacementDrawnUntil.store(0);replacementRequested.store(false);
	enabled.store(value,std::memory_order_release);
}
std::uint32_t Resolve(const NVEvalSourceSpec& spec) {
#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
	return TestNVEvalResolve(spec.plugin,spec.localID);
#else
	auto* data=RE::TESDataHandler::GetSingleton();
	const auto* file=data ? data->LookupModByName(spec.plugin) : nullptr;
	if(!file || file->compileIndex==0xff || spec.localID>(file->IsLight()?0xfffu:0xffffffu)) return 0;
	const auto id=file->IsLight() ? 0xfe000000u|(std::uint32_t(file->smallFileCompileIndex)<<12)|spec.localID :
		(std::uint32_t(file->compileIndex)<<24)|spec.localID;
	auto* form=RE::TESForm::GetFormByID(id);
	return form && form->Is(RE::ENUM_FORM_ID::kIMAD) ? id : 0;
#endif
}
void Log(std::string_view text) {
#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
	(void)text;
#else
	REX::INFO("nv evaluation: {}",text);
#endif
}
bool LoadIdentities() {
	std::vector<NVEvalSourceSpec> specs{{"Fallout4.esm",0x1e5dc3},{"Fallout4.esm",0x1d16ea},{"Fallout4.esm",0x1e5dc2}};
	std::ifstream f(sourcesPath,std::ios::binary);
	if(f) {
		std::string text(8193,'\0');f.read(text.data(),text.size());text.resize(static_cast<std::size_t>(f.gcount()));
		std::vector<NVEvalSourceSpec> extras;
		if(!ParseNVEvalSources(text,extras)) { Log("source configuration rejected: invalid syntax or too many entries");return false; }
		if(specs.size()+extras.size()>identities.size()) { Log("source configuration rejected: too many entries");return false; }
		for(auto& s:extras) specs.push_back(std::move(s));
	}
	identityCount=0;
	for(const auto& spec:specs) {
		const auto id=Resolve(spec);
		if(!id) { if(GetRuntimeSettings().diagnostics) Log("source unavailable: "+spec.plugin+"|"+std::to_string(spec.localID));continue; }
		for(std::size_t i=0;i<identityCount;++i) if(identities[i].runtime==id) {
			Log("source configuration rejected: duplicate runtime identity for "+spec.plugin+"|"+std::to_string(spec.localID));return false;
		}
		identities[identityCount++]={spec.plugin,spec.localID,id};
	}
	return identityCount>0;
}
std::string Describe(const NVEvalSample& s) {
	std::ostringstream o;
	const auto& id=identities[s.sourceSlot];
	o<<std::fixed<<std::setprecision(6)<<"stamp="<<s.timestamp<<" lag="<<Now()-s.timestamp<<std::defaultfloat<<std::setprecision(7)<<" source="<<id.plugin<<'|'<<std::hex<<id.local<<" runtime="<<s.formID<<std::dec
	 <<" seq="<<s.sequence<<" gen="<<s.generation<<" uiSeen="<<s.uiSeen<<" thread="<<s.threadID
	 <<" depth="<<s.depth<<" frame="<<s.entryFrame<<'/'<<s.mergeFrame<<" scene="<<s.scene
	 <<" caller="<<std::hex<<s.evalCallerRva<<'/'<<s.mergeCallerRva<<std::dec
	 <<" age="<<s.age<<" duration="<<s.duration<<" anim="<<s.animatable
	 <<" target="<<s.target<<" strength="<<s.strength<<'/'<<s.mergeStrength;
	const auto block=[&](const char* name,const auto& values) { o<<' '<<name<<"=[";for(float v:values)o<<v<<',';o<<']'; };
	block("mult",s.mult);block("add",s.add);block("mod",s.mod);
	return o.str();
}
} // namespace

void InstallNightVisionEvaluationProbe() {
	if(installationAttempted) return;
	installationAttempted=true;
	const auto settings=GetRuntimeSettings();
	if(!settings.nightVision && !settings.diagnostics) {Log("disabled by settings; original NV retained");return;}
	// Startup-only settings. Hooks remain process-lifetime pass-throughs on
	// disabled sessions; live replacement never requires diagnostic controls.
	if(!VerifyLayout()) { Log("startup rejected: .240 layout/binding fingerprints failed; no hooks installed");return; }
	if(!LoadIdentities()) { Log("startup rejected: no usable source identities; no hooks installed");return; }
	const auto init=MH_Initialize();
	if(init!=MH_OK && init!=MH_ERROR_ALREADY_INITIALIZED) { Log("MinHook initialization failed");return; }
	stateAddress=Address(2712479);
	expectedMergeCaller=Address(2199986)+0x75a;
	imageBase=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
	auto* eval=reinterpret_cast<void*>(Address(2199986));
	auto* accum=reinterpret_cast<void*>(Address(2316613));
	// Trampolines remain valid for process lifetime even on partial installation.
	// Observation stays off until both hooks are enabled. No live removal race.
	if(MH_CreateHook(eval,reinterpret_cast<void*>(&EvaluateHook),reinterpret_cast<void**>(&originalEvaluate))!=MH_OK ||
		MH_CreateHook(accum,reinterpret_cast<void*>(&AccumulateHook),reinterpret_cast<void**>(&originalAccumulate))!=MH_OK) {
		Log("hook creation failed; observation disabled");return;
	}
	if(MH_EnableHook(accum)!=MH_OK || MH_EnableHook(eval)!=MH_OK) {
		Log("hook enable failed; any installed hook is pass-through only");return;
	}
	installed.store(true,std::memory_order_release);
	SetEnabled(settings.nightVision || settings.diagnostics);
	SetNVReplacementRequested(settings.nightVision && enabled.load());
	Log("installed source/accumulator hooks; sources="+std::to_string(identityCount)+
		" replacement="+(settings.nightVision?"on":"off")+" diagnostics="+(settings.diagnostics?"on":"off"));
}
void TickNightVisionEvaluationProbe() {
	if(!installed.load(std::memory_order_acquire)) return;
	std::unique_lock tickLock(tickMutex,std::try_to_lock);
	if(!tickLock.owns_lock()) return;
	++uiSeen;
	const auto now=Now();
	if(now>=nextControl.load()) {
		nextControl=now+1;
		const auto settings=GetRuntimeSettings();
		SetEnabled(settings.nightVision || settings.diagnostics);
		replacementMode.store(0);
		SetNVReplacementRequested(settings.nightVision && enabled.load());
	}
	if(now>=nextBudget) {
		nextBudget=now+1;
		logBudget=kNVLogLinesPerSecond;
	}
	// Drain every tick so queue age stays near the sampling interval; the log
	// itself is capped, and excess drained records count as dropped diagnostics.
	std::array<NVEvalSample,8> samples{};
	const auto count=Drain(samples.data(),samples.size());
	for(std::size_t i=0;i<count;++i) {
		if(GetRuntimeSettings().diagnostics && logBudget) { --logBudget;Log(Describe(samples[i])); }
		else if(GetRuntimeSettings().diagnostics) ++dropped;
	}
	if(GetRuntimeSettings().diagnostics && now>=nextSummary) {
		nextSummary=now+1;
		Log("summary enabled="+std::to_string(enabled.load())+" evaluations="+std::to_string(evaluations.load())+
			" recognized="+std::to_string(recognized.load())+" merges="+std::to_string(merges.load())+
			" captured="+std::to_string(captured.load())+" rejected="+std::to_string(rejected.load())+
			" dropped="+std::to_string(dropped.load())+" callerMismatch="+std::to_string(callerMismatch.load())+
			" suppressed="+std::to_string(suppressed.load()));
	}
}
void ResetNightVisionEvaluationProbe(bool allowed) {
	sessionAllowed.store(allowed);
	SetEnabled(false);
	nextControl.store(0);
}
bool ReadNVReplacementState(double now, NVReplacementState& out) {
	out={};
	std::scoped_lock lock(queueMutex);
	if(liveFault.load()) return false;
	std::uint32_t frame{};bool scene{};FrameMarker(frame,scene);
	if(!scene) return false;
	const NVEvalSample* selected=nullptr;
	unsigned count=0;
	for(std::size_t i=0;i<identityCount;++i) {
		const auto& candidate=liveSamples[i];
		// Source evaluation can follow Render_UI entry in frame N. UI N+1
		// therefore consumes evaluation N. Permit exactly that phase offset,
		// never an older or future frame; entry/merge must still match.
		if(!ValidLiveSample(candidate,now) || std::uint32_t(frame-candidate.mergeFrame)>1 ||
			candidate.threadID!=GetCurrentThreadId()) continue;
		++count;
		// An already replaced source remains selected; other simultaneous
		// sources are forwarded, never silently swallowed or substituted for it.
		if(!selected || candidate.suppressed) selected=&candidate;
	}
	if(!selected || (count>1 && !selected->suppressed)) return false;
	const auto& s=*selected;
	out.active=true;out.fromSource=true;out.sourceLocal=identities[s.sourceSlot].local;
	out.strength=std::clamp(s.mergeStrength,0.f,1.f);
	out.sourceSlot=s.sourceSlot;out.formID=s.formID;out.threadID=s.threadID;out.frame=s.mergeFrame;
	out.generation=s.generation;out.sequence=s.sequence;out.suppressed=s.suppressed;
	out.tint[0]=s.mult[13];out.tint[1]=s.mult[14];out.tint[2]=s.mult[15];out.tint[3]=s.mult[12];
	// Scalar parameter update at the pinned helper: old + w*(old*m+a-old).
	// Use the neutral scalar parameter (1) as the replacement's base. Tint is
	// accumulated separately by that helper and must NOT be weighted again.
	constexpr unsigned lanes[]{10,11,9};
	for(unsigned i=0;i<3;++i) out.grading[i]=1.f+s.mergeStrength*(s.mult[lanes[i]]+s.add[lanes[i]]-1.f);
	out.age=now-s.timestamp;
	return true;
}
void MarkNVReplacementDrawn(double now, const NVReplacementState& state) {
	std::scoped_lock lock(queueMutex);
	if(!replacementRequested.load() || liveFault.load() || state.sourceSlot>=identityCount) return;
	const auto& sample=liveSamples[state.sourceSlot];
	std::uint32_t frame{};bool scene{};FrameMarker(frame,scene);
	if(!scene || std::uint32_t(frame-sample.mergeFrame)>1) return;
	if(!state.active || !ValidLiveSample(sample,now) || state.sequence!=sample.sequence ||
		state.generation!=sample.generation || state.formID!=sample.formID ||
		state.threadID!=GetCurrentThreadId() || state.frame!=sample.mergeFrame) return;
	drawn={sample.generation,sample.sourceSlot,sample.formID,sample.threadID,sample.mergeFrame,sample.accumulator,now};
	replacementDrawnUntil.store(now+kNVSuppressionWindow,std::memory_order_release);
}
void RevokeNVReplacementDrawn() { replacementDrawnUntil.store(0,std::memory_order_release); }
void SetNVReplacementRequested(bool value) { replacementRequested.store(value); if(!value) RevokeNVReplacementDrawn(); }
bool NVReplacementRequested() { return replacementRequested.load(); }
int NVReplacementMode() { return replacementMode.load(); }
bool NVSuppressionActive(double now) {
	return enabled.load() && sessionAllowed.load() && replacementRequested.load(std::memory_order_acquire) &&
		std::isfinite(now) && now>0 && now<=replacementDrawnUntil.load(std::memory_order_acquire);
}

#if defined(NATIVE_OVERLAYS_NV_EVALUATION_TESTS)
std::size_t DrainNVEvalTestSamples(NVEvalSample* out,std::size_t capacity) { return Drain(out,capacity); }
NVEvalTestStats ReadNVEvalTestStats() { return {evaluations.load(),recognized.load(),merges.load(),captured.load(),rejected.load(),dropped.load(),callerMismatch.load()}; }
std::uint64_t ReadNVEvalSuppressedCount() { return suppressed.load(); }
void EnableNVEvalTestProbe(bool value) { SetEnabled(value); }
std::uint32_t NVEvalTestDepth() { return context ? context->sample.depth : 0; }
#endif
} // namespace ovl
#endif
