// Host regression tests for the same CPU worker, validation, upload policy and
// atomic resource-set commit used by Renderer. No D3D/game/display claims.
#include "../native/src/LoadRetry.h"
#include "../native/src/TextureWorker.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>

namespace
{
int failures = 0;
void Check(bool ok, const char *name)
{
	std::cout << (ok ? "  PASS  " : "  FAIL  ") << name << '\n';
	failures += !ok;
}
template <class F> bool Wait(F &&fn)
{
	const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (std::chrono::steady_clock::now() < end)
	{
		if (fn())
			return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return false;
}
void Put(std::vector<std::uint8_t> &v, std::size_t offset, std::uint32_t value)
{
	std::memcpy(v.data() + offset, &value, 4);
}
std::vector<std::uint8_t> DDS(unsigned w = 4, unsigned h = 4, unsigned mips = 1, unsigned block = 16)
{
	std::size_t size = 128;
	for (unsigned i = 0, x = w, y = h; i < mips; ++i, x = std::max(1u, x / 2), y = std::max(1u, y / 2))
		size += std::size_t((x + 3) / 4) * ((y + 3) / 4) * block;
	std::vector<std::uint8_t> v(size);
	Put(v, 0, 0x20534444);
	Put(v, 4, 124);
	Put(v, 12, h);
	Put(v, 16, w);
	Put(v, 28, mips);
	Put(v, 76, 32);
	Put(v, 80, 4);
	Put(v, 84, block == 8 ? 0x31495441 : 0x32495441);
	return v;
}
void Save(const std::filesystem::path &p, const std::vector<std::uint8_t> &v)
{
	std::ofstream f(p, std::ios::binary);
	f.write(reinterpret_cast<const char *>(v.data()), v.size());
	if (!f)
		throw std::runtime_error("fixture write failed");
}
struct Scratch
{
	std::filesystem::path path =
		std::filesystem::temp_directory_path() / ("ovl-resources-" + std::to_string(std::random_device{}()));
	Scratch() { std::filesystem::create_directory(path); }
	~Scratch()
	{
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}
};
void Headers()
{
	std::cout << "DDS validation and allocation accounting\n";
	ovl::DDSInfo info;
	std::string error;
	auto v = DDS(8, 4, 4);
	Check(ovl::InspectDDS(v, info, error) && info.width == 8 && info.height == 4 && info.mips == 4 &&
			  info.gpuBytes == 80,
		  "BC5 includes every mip and 4x4 minimum block");
	Check(ovl::InspectDDS(DDS(8, 4, 4, 8), info, error) && info.gpuBytes == 40,
		  "BC4 has half the BC5 footprint");
	auto bad = v;
	bad.pop_back();
	Check(!ovl::InspectDDS(bad, info, error), "truncated final mip rejected");
	bad = v;
	Put(bad, 28, 99);
	Check(!ovl::InspectDDS(bad, info, error), "impossible mip count rejected");
	bad = v;
	Put(bad, 16, 0xffffffff);
	Check(!ovl::InspectDDS(bad, info, error), "oversized dimensions rejected without arithmetic overflow");
	bad = v;
	Put(bad, 112, 0x200);
	Check(!ovl::InspectDDS(bad, info, error), "legacy cube rejected");
	bad = v;
	Put(bad, 24, 2);
	Check(!ovl::InspectDDS(bad, info, error), "legacy volume rejected");
	auto dx = v;
	dx.insert(dx.begin() + 128, 20, 0);
	Put(dx, 84, 0x30315844);
	Put(dx, 128, 83);
	Put(dx, 132, 3);
	Put(dx, 140, 1);
	Check(ovl::InspectDDS(dx, info, error) && info.gpuBytes == 80, "DX10 single BC5 texture accepted");
	bad = dx;
	Put(bad, 140, 2);
	Check(!ovl::InspectDDS(bad, info, error), "DX10 arrays rejected");
	bad = dx;
	Put(bad, 136, 4);
	Check(!ovl::InspectDDS(bad, info, error), "DX10 cubes rejected");
	bad = dx;
	Put(bad, 128, 0xffffffff);
	Check(!ovl::InspectDDS(bad, info, error), "unknown DXGI format rejected");
	bad = dx;
	bad.resize(140);
	Check(!ovl::InspectDDS(bad, info, error), "truncated extended header rejected");
	// Exact candidate-sized RGBA atlas takes the same validated DDS/worker path.
	std::vector<std::uint8_t> atlas(39321668);
	for(auto [at,value]:{std::pair{0u,0x20534444u},{4u,124u},{12u,2880u},{16u,2560u},{28u,12u},{76u,32u},{80u,4u},{84u,0x30315844u},{128u,28u},{132u,3u},{140u,1u}})Put(atlas,at,value);
	unsigned metadata[]={ovl::kDirectionalAtlasMagic,1,2560,1440,256,144,2,64,8,2080,1184};
	for(unsigned i=0;i<11;++i)Put(atlas,32+i*4,metadata[i]);
	Check(ovl::InspectDDS(atlas,info,error) && info.directionalAtlas && info.gpuBytes==39321520,"directional atlas validates full payload and tracked GPU bytes");
	Put(atlas,36,2);Check(!ovl::InspectDDS(atlas,info,error),"height version with interval fields rejected before upload");
	unsigned heightMetadata[]={ovl::kDirectionalAtlasMagic,2,2560,1440,16,8,0,0,0,0,0};
	for(unsigned i=0;i<11;++i)Put(atlas,32+i*4,heightMetadata[i]);
	Check(ovl::InspectDDS(atlas,info,error) && info.directionalAtlas && info.heightAtlas && info.gpuBytes==39321520,"height atlas uses same exact DDS payload/resource accounting");
	atlas.push_back(0);Check(!ovl::InspectDDS(atlas,info,error),"trailing height payload rejected");atlas.pop_back();
	Put(atlas,36,3);Check(!ovl::InspectDDS(atlas,info,error),"unknown directional atlas version rejected before upload");
	atlas.resize(148);Check(!ovl::InspectDDS(atlas,info,error),"tagged but missing atlas payload rejected before upload");
	std::mt19937 random(521);
	bool safe = true;
	for (int i = 0; i < 10000; ++i)
	{
		bad = dx;
		for (int j = 0; j < 4; ++j)
			Put(bad, (random() % 37) * 4, random());
		if (ovl::InspectDDS(bad, info, error))
			safe &= info.gpuBytes <= bad.size() && info.width <= 16384 && info.height <= 16384;
	}
	Check(safe, "10,000 mutated headers remain allocation-bounded");
}
void Budgets()
{
	std::cout << "GPU submission policy (no real GPU)\n";
	ovl::UploadBudget b;
	Check(b.Allows(20 * 1024 * 1024, 100), "one indivisible oversized upload can make progress");
	b.Used(20 * 1024 * 1024);
	Check(!b.Allows(1, 0), "no second upload after oversized first upload");
	b = {};
	b.Used(4 * 1024 * 1024);
	Check(b.Allows(4 * 1024 * 1024, 1), "second upload can exactly fill 8 MiB budget");
	Check(!b.Allows(4 * 1024 * 1024 + 1, 1), "second upload cannot exceed byte budget");
	Check(!b.Allows(1, 2), "elapsed 2 ms prevents additional uploads");
	b.Used(1);
	Check(!b.Allows(1, 0), "at most two GPU creations per submission");
}
void AtomicSets()
{
	std::cout << "Atomic material/overlay resource sets\n";
	using Ptr = std::shared_ptr<int>;
	struct Layer
	{
		bool loaded{};
		Ptr texture, normalMap, materialMap, flowMap, flowMask, stagedTexture, stagedNormal, stagedMaterial, stagedFlow, stagedFlowMask;
		ovl::LoadRetry retry;
	};
	auto pointer = [](int v) { return std::make_shared<int>(v); };
	std::vector<Layer> layers(2);
	for (auto &l : layers)
	{
		l.texture = pointer(1);
		l.normalMap = pointer(2);
		l.materialMap = pointer(3);
		l.flowMask = pointer(7);
		l.stagedFlowMask = pointer(8);
		l.stagedTexture = pointer(4);
		l.stagedNormal = pointer(5);
		l.stagedMaterial = pointer(6);
	}
	layers[0].loaded = true;
	Check(!ovl::CommitPreparedTextures(layers) && *layers[0].texture == 1 && *layers[1].materialMap == 3 && *layers[0].flowMask==7,
		  "incomplete replacement retains every old layer and data map");
	for (int i = 0; i < 3; ++i)
		layers[1].retry.Failed(i * 2);
	Check(layers[1].retry.Exhausted() && !ovl::CommitPreparedTextures(layers) && *layers[0].texture == 1,
		  "corrupt required map cannot partially replace ready overlay");
	layers[1].retry = {};
	layers[1].loaded = true;
	Check(ovl::CommitPreparedTextures(layers) && *layers[0].texture == 4 && *layers[1].normalMap == 5 &&
			  *layers[1].materialMap == 6 && *layers[0].flowMask==8 && !layers[0].stagedFlowMask,
		  "all complete layers commit together");
	Check(!layers[0].stagedTexture && ovl::CommitPreparedTextures(layers) && *layers[0].texture == 4,
		  "completed set is idempotent on later frames");
	layers.clear();
	Check(!ovl::CommitPreparedTextures(layers), "empty set never activates an overlay");

	struct Owner {
		std::int32_t handle{};
		bool visible{true}, active{true}, rain{true};
		struct Opacity { float value{1.f}, target{1.f}; } opacity;
		std::uint64_t definitionTicket{};
		std::string reloadState{"idle"}, path{"committed.json"};
		std::vector<Layer> layers{1};
	};
	std::array<Owner, 8> owners;
	for (std::size_t i = 0; i < owners.size(); ++i) {
		auto &o = owners[i];
		o.handle = static_cast<std::int32_t>(i);
		auto &l = o.layers.front();
		l.texture = pointer(10); l.loaded = true;
	}
	owners[0].visible = false;              // legacy slot, not eligible
	owners[1].visible = false;              // requester, do not invalidate its views
	owners[2].opacity = {.1f, 0.f};          // still fading out and visible
	owners[3].opacity = {0.f, 1.f};          // just starting its fade-in
	owners[4].visible = false;
	owners[4].reloadState = "preparing";    // protect a replacement's last-ready art
	owners[5].visible = false;
	owners[5].definitionTicket = 7;         // parser owns an in-flight request
	owners[6].opacity = {0.f, 0.f};          // NCR after completed fade, still visible=true
	owners[7].visible = false;              // another independent hidden overlay
	auto &victim = owners[6].layers.front();
	victim.normalMap = owners[1].layers.front().normalMap = pointer(42);
	victim.materialMap = pointer(88);
	victim.stagedFlow = pointer(24);
	victim.stagedFlowMask = pointer(25);
	victim.retry.Failed(1);
	const std::weak_ptr<int> privateView = victim.materialMap;
	const std::weak_ptr<int> sharedView = victim.normalMap;
	std::vector<int> reclaimed;
	bool fits = true;
	const auto trim = [&](const Owner &o) { reclaimed.push_back(o.handle); fits = true; };
	ovl::ReclaimHiddenOwnedTextures(owners, 1, [&] { return fits; }, trim);
	Check(reclaimed.empty() && owners[6].active, "no eviction while budget fits");
	fits = false;
	ovl::ReclaimHiddenOwnedTextures(owners, 1, [&] { return fits; }, trim);
	Check(reclaimed == std::vector<int>{6} && owners[7].active, "pressure evicts only enough deliberately hidden owners");
	Check(privateView.expired() && !sharedView.expired(), "released views retain other owners' independent references");
	Check(!owners[6].active && !victim.loaded && !victim.texture && !victim.stagedFlow && !victim.stagedFlowMask && victim.retry.Due(0),
		  "eviction clears committed/staged resources and permits immediate re-preparation");
	Check(owners[6].path == "committed.json" && owners[6].rain && owners[6].visible && owners[6].opacity.target == 0.f,
		  "eviction preserves definition, permissions and visibility policy");
	Check(!ovl::CommitPreparedTextures(owners[6].layers), "unprepared evicted art cannot draw");
	owners[6].opacity = {0.f,1.f};
	victim.stagedTexture = pointer(6); victim.loaded = true;
	Check(ovl::CommitPreparedTextures(owners[6].layers) && *victim.texture == 6, "hidden owner can return via normal atomic preparation");
	fits = false;
	ovl::ReclaimHiddenOwnedTextures(owners, 6, [&] { return fits; }, trim);
	Check(reclaimed == std::vector<int>{6,1} && victim.texture, "reverse transition restores one owner while making room from another");
}
void RealFiles()
{
	std::cout << "Async filesystem preparation\n";
	Scratch scratch;
	ovl::TextureWorker worker;
	const auto path = scratch.path / "good.dds";
	Save(path, DDS(8, 4, 4));
	auto ticket = worker.Request(path.string());
	Check(ticket && Wait([&] { return bool(worker.Peek(ticket)); }), "worker prepares DDS asynchronously");
	auto result = worker.Peek(ticket);
	Check(result && result->error.empty() && result->data.size() == 208 && result->info.gpuBytes == 80,
		  "prepared file carries validated bytes and exact allocation size");
	const auto stamp = result ? result->stamp : std::filesystem::file_time_type{};
	worker.Retire(ticket);
	result.reset();
	ticket = worker.Request(path.string(), true, stamp);
	Wait([&] { return bool(worker.Peek(ticket)); });
	result = worker.Peek(ticket);
	Check(result && result->unchanged && result->data.empty(),
		  "timestamp cache validation happens on worker without re-reading payload");
	worker.Retire(ticket);
	result.reset();
	Save(path, DDS(4, 4));
	std::filesystem::last_write_time(path, stamp + std::chrono::seconds(2));
	ticket = worker.Request(path.string(), true, stamp);
	Wait([&] { return bool(worker.Peek(ticket)); });
	result = worker.Peek(ticket);
	Check(result && !result->unchanged && result->error.empty() && result->info.gpuBytes == 16,
		  "changed timestamp triggers fresh preparation");
	worker.Retire(ticket);
	result.reset();
	ticket = worker.Request((scratch.path / "missing.dds").string());
	Wait([&] { return bool(worker.Peek(ticket)); });
	result = worker.Peek(ticket);
	Check(result && !result->error.empty() && result->data.empty(),
		  "missing file publishes error, not a drawable resource");
	worker.Retire(ticket);
	result.reset();
	auto bad = DDS();
	bad.resize(512 * 1024);
	Put(bad, 0, 0);
	Save(path, bad);
	ticket = worker.Request(path.string());
	Wait([&] { return bool(worker.Peek(ticket)); });
	result = worker.Peek(ticket);
	Check(result && !result->error.empty() && result->data.capacity() == 0,
		  "invalid file releases allocation as well as logical byte count");
	worker.Retire(ticket);
	result.reset();
	std::filesystem::resize_file(path, ovl::TextureWorker::maxFileBytes + 1);
	ticket = worker.Request(path.string());
	Wait([&] { return bool(worker.Peek(ticket)); });
	result = worker.Peek(ticket);
	Check(result && !result->error.empty() && result->data.empty(),
		  "oversized file rejected before allocation/read");
	worker.Retire(ticket);
	Check(worker.GetStats().jobs == 0 && worker.GetStats().bytes == 0,
		  "consumed/failed tickets leave no queued memory");
}
void Races()
{
	std::cout << "Lifecycle cancellation and backpressure\n";
	std::atomic_bool entered = false, release = false;
	ovl::TextureWorker worker(
		[&](const std::string &name)
		{
			if (name == "old")
			{
				entered = true;
				while (!release.load())
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			auto result = std::make_shared<ovl::PreparedTexture>();
			result->data.resize(32);
			return result;
		});
	const auto old = worker.Request("old");
	const bool running = Wait([&] { return entered.load(); });
	worker.CancelAll();
	const auto fresh = worker.Request("new");
	release = true;
	Check(running && fresh > old && Wait([&] { return bool(worker.Peek(fresh)); }) && !worker.Peek(old),
		  "load/new-game reset cannot publish stale in-flight result into new generation");
	worker.Retire(fresh);
	const auto orphan = worker.Request("released-instance");
	worker.Retire(orphan);
	Check(Wait([&] { return worker.GetStats().jobs == 0; }) && !worker.Peek(orphan),
		  "released ticket cannot later publish a result");
	for (int i = 0; i < 200; ++i)
	{
		const auto id = worker.Request("rapid-equip");
		if (i % 2)
			worker.Retire(id);
		else
			worker.CancelAll();
	}
	worker.CancelAll();
	Check(worker.GetStats().jobs == 0 && worker.GetStats().bytes == 0,
		  "rapid equip/release/reset leaves no published or queued results");
	worker.Stop();
	Check(!worker.Request("after-stop"), "worker shutdown rejects later requests");

	std::atomic_bool gate = false;
	ovl::TextureWorker bounded(
		[&](const std::string &)
		{
			while (!gate.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			auto r = std::make_shared<ovl::PreparedTexture>();
			r->data.resize(1024 * 1024);
			return r;
		});
	std::vector<std::uint64_t> ids;
	for (std::size_t i = 0; i < ovl::TextureWorker::maxJobs; ++i)
		ids.push_back(bounded.Request("bounded"));
	const bool full = !bounded.Request("overflow");
	gate = true;
	Check(full && ids.front() && ids.back(), "pending plus completed jobs share strict 64-ticket bound");
	Check(Wait([&] { return bounded.GetStats().ready == 64; }) &&
			  bounded.GetStats().bytes == ovl::TextureWorker::maxReadyBytes,
		  "CPU published bytes stay at 64 MiB ceiling");
	bounded.CancelAll();
	Check(bounded.GetStats().jobs == 0 && bounded.GetStats().bytes == 0,
		  "session reset releases full ready queue without GPU work");

	std::atomic_int prepares=0;
	ovl::TextureWorker pressure([&](const std::string& name) {
		auto r=std::make_shared<ovl::PreparedTexture>();
		r->data.resize((name=="large" ? 32u : 24u)*1024*1024);
		++prepares;
		return r;
	});
	const auto a=pressure.Request("small"), b=pressure.Request("small"), c=pressure.Request("large");
	Check(Wait([&]{return prepares.load()==3 && pressure.GetStats().ready==2;}) &&
		!pressure.Peek(c) && pressure.GetStats().bytes==48u*1024*1024,
		"in-flight result waits for CPU byte capacity without publishing over budget");
	pressure.Retire(a);
	Check(Wait([&]{return bool(pressure.Peek(c));}) && pressure.GetStats().bytes==56u*1024*1024,
		"consumption wakes capacity-blocked publisher");
	pressure.Retire(b);pressure.Retire(c);
	pressure.Request("small");pressure.Request("small");const auto stale=pressure.Request("large");
	const bool blocked=Wait([&]{return prepares.load()==6 && pressure.GetStats().ready==2;});
	pressure.CancelAll();const auto next=pressure.Request("small");
	Check(blocked && Wait([&]{return bool(pressure.Peek(next));}) && !pressure.Peek(stale),
		"session cancellation wakes and discards capacity-blocked stale publication");
	pressure.CancelAll();
}
} // namespace
int main(int argc, char **argv)
{
	try
	{
		Headers();
		Budgets();
		AtomicSets();
		RealFiles();
		Races();
		if (argc > 1)
		{
			std::cout << "Package DDS worker audit\n";
			ovl::TextureWorker worker;
			unsigned count = 0;
			for (const auto &entry : std::filesystem::directory_iterator(argv[1]))
				if (entry.path().extension() == ".dds")
				{
					const auto id = worker.Request(entry.path().string());
					const bool ready = Wait([&] { return bool(worker.Peek(id)); });
					auto r = worker.Peek(id);
					Check(ready && r && r->error.empty(), entry.path().filename().string().c_str());
					worker.Retire(id);
					++count;
				}
			const auto expected = argc > 2 ? std::stoul(argv[2]) : 10u;
			Check(count > 0 && count == expected, "expected package DDS count passes real CPU preparation");
		}
	}
	catch (const std::exception &e)
	{
		std::cerr << e.what() << '\n';
		++failures;
	}
	std::cout << (failures ? "FAILED" : "OK") << " (" << failures << " failures)\n";
	return failures ? 1 : 0;
}
