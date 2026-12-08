// Included privately by EngineLighting.cpp after the guarded memory reader.
using RoomUpdateFn=void(*)(void*,void*);
RoomUpdateFn originalRoomUpdate{};
bool roomBoxLayoutVerified{};
struct ObservedRoom {
	EnvironmentRoomContext context;
	LightVector eye{};
};
// No cross-thread handoff; reject if the stock update is on a different thread.
thread_local ObservedRoom observedRoom;

std::uintptr_t PrimaryCuller() noexcept {
	static REL::Relocation<std::uintptr_t> slot{REL::ID(2712909)};
	std::uintptr_t culler{};
	SafeRead(reinterpret_cast<const void*>(slot.get()),0,&culler,8);
	return culler;
}

EnvironmentRoomContext DecodePrimaryRoom(std::uintptr_t culler,std::uintptr_t scene,
	std::uintptr_t camera,std::uint32_t frame) noexcept {
	static REL::Relocation<std::uintptr_t> entry{RE::VTABLE::BSPortalGraphEntry[0]};
	static REL::Relocation<std::uintptr_t> graph{RE::VTABLE::BSPortalGraph[0]};
	static REL::Relocation<std::uintptr_t> room{RE::VTABLE::BSMultiBoundRoom[0]};
	return ReadEnvironmentRoom(SafeRead,reinterpret_cast<const void*>(culler),scene,camera,frame,
		entry.get(),graph.get(),room.get());
}

void ObservePrimaryRoom(std::uintptr_t culler) noexcept {
	if(!culler || culler!=PrimaryCuller())return;
	observedRoom={};
	static REL::Relocation<std::uintptr_t> state{REL::ID(2712479)};
	const auto* address=reinterpret_cast<const void*>(state.get());
	std::uintptr_t scene{}, sceneAfter{};
	std::uint32_t frame{}, frameAfter{};
	bool interior{};
	if(!StatePlausible(address,interior,frame) || !interior || !SafeRead(address,0,&scene,8))return;
	const auto camera=reinterpret_cast<std::uintptr_t>(RE::Main::WorldRootCamera());
	ObservedRoom candidate{DecodePrimaryRoom(culler,scene,camera,frame)};
	if(!candidate.context.room || !SafeRead(reinterpret_cast<const void*>(camera),0xa0,candidate.eye.data(),12) ||
		!FiniteRange(candidate.eye.data(),3,-1e7f,1e7f) || !SafeRead(address,0,&sceneAfter,8) ||
		!SafeRead(address,0x40,&frameAfter,4) || sceneAfter!=scene || frameAfter!=frame)return;
	observedRoom=candidate;
}

void RoomUpdateHook(void* tes,void* process) {
	originalRoomUpdate(tes,process);
	ObservePrimaryRoom(reinterpret_cast<std::uintptr_t>(process));
}

void InstallRoomLightingObserver() {
	// The ordinary collector still works on builds without a verified room layout.
	if(REX::FModule::GetExecutingModule().GetFileVersion()!=REL::Version{1,11,240,0})return;
	static REL::Relocation<const unsigned char*> updater{REL::ID(2192134)};
	static REL::Relocation<const unsigned char*> primaryGetter{REL::ID(2318325)};
	static REL::Relocation<std::uintptr_t> cullerSlot{REL::ID(2712909)};
	constexpr unsigned char prologue[]{0x48,0x89,0x54,0x24,0x10,0x48,0x89,0x4c,0x24,0x08};
	constexpr unsigned char readsCamera[]{0x48,0x8b,0x7a,0x18};
	constexpr unsigned char slotLoad[]{0x48,0x8b,0x05};
	std::int32_t disp{};
	if(!Matches(updater.get(),0,prologue) || !Matches(updater.get(),0x1d,readsCamera) ||
		!Matches(primaryGetter.get(),0,slotLoad) || !SafeRead(primaryGetter.get(),3,&disp,4) ||
		reinterpret_cast<std::uintptr_t>(primaryGetter.get()+7)+disp!=cullerSlot.get()) {
		REX::INFO("room lighting: stock room source fingerprint rejected");return;
	}
	auto* target=const_cast<unsigned char*>(updater.get());
	const auto init=MH_Initialize();
	if(init!=MH_OK && init!=MH_ERROR_ALREADY_INITIALIZED)return;
	if(MH_CreateHook(target,reinterpret_cast<void*>(&RoomUpdateHook),reinterpret_cast<void**>(&originalRoomUpdate))!=MH_OK)return;
	if(MH_EnableHook(target)!=MH_OK) {MH_RemoveHook(target);originalRoomUpdate=nullptr;return;}
	static REL::Relocation<const unsigned char*> luminance{REL::ID(2318428)};
	constexpr unsigned char boxBranch[]{0x83,0xf8,0x05,0x0f,0x85};
	// +0x80 requires a signed disp32 (not the disp8 form used by +0x60).
	constexpr unsigned char boxRows[]{0x0f,0x10,0x77,0x60,0x0f,0x10,0x9f,0x80,0x00,0x00,0x00};
	roomBoxLayoutVerified=Matches(luminance.get(),0x16c,boxBranch) && Matches(luminance.get(),0x175,boxRows);
	REX::INFO("room lighting: camera room observer installed; box layout verified={}",roomBoxLayoutVerified);
}

EnvironmentRoomContext CurrentLightingRoom(const EnvironmentLightingSample& sample,const EngineLightTypes& types) noexcept {
	if(!originalRoomUpdate)return {};
	const auto& seen=observedRoom;
	if(!seen.context.room || sample.camera.outdoors || seen.context.scene!=types.scene ||
		seen.context.camera!=types.camera || seen.context.engineFrame!=sample.engineFrame || seen.eye!=sample.eye)return {};
	const auto current=DecodePrimaryRoom(PrimaryCuller(),types.scene,types.camera,sample.engineFrame);
	if(current.room!=seen.context.room || current.graph!=seen.context.graph)return {};
	return current;
}
