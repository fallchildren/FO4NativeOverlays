#include "../native/src/DefinitionWorker.h"
#include "../native/src/MetricWindow.h"
#include "../native/src/Json.h"
#include <iostream>
#include <future>
#include <random>

using namespace ovl;
static int checks = 0, failures = 0;
static void Check(bool ok, const char *label)
{
	++checks;
	if (!ok)
	{
		++failures;
		std::cerr << "FAIL " << label << '\n';
	}
}
template <class F> static bool Until(F f)
{
	for (int i = 0; i < 4000; ++i)
	{
		if (f())
			return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return false;
}
static bool Parses(const std::string &text)
{
	OverlayDefinition d;
	std::string e;
	return ParseOverlay(text, d, e);
}
int main()
{
	const std::string valid = R"({"layers":[{"texture":"a.dds"}]})";
	Check(Parses(valid), "unversioned definitions retain schema 1");
	for (const auto &n : {"01", "-01", "1.", "1e", "1e+", "1+2", "1-2", "1.2.3", "--1", "1e999", "1e-999"})
	{
		std::string error;
		json::Value::Parse(n, error);
		Check(!error.empty(), "strict numeric grammar and representable range");
	}
	for (const auto &n : {"0", "-0", "1.25", "-10.5e-2", "2E+4"})
	{
		std::string e;
		json::Value::Parse(n, e);
		Check(e.empty(), "valid JSON numbers");
	}
	for (const auto &text :
		 {R"({"a":1,"a":2})", R"("\uXYZQ")", R"("\uD800")", R"("\uDC00")", R"("\uD800\u0030")", "\"raw\nnewline\""})
	{
		std::string e;
		json::Value::Parse(text, e);
		Check(!e.empty(), "reject ambiguity, invalid unicode and raw controls");
	}
	std::string e;
	auto unicode = json::Value::Parse(R"("\u00e4\uD83D\uDE00")", e);
	Check(e.empty() && unicode.AsString() == "\xc3\xa4\xf0\x9f\x98\x80",
		  "unicode escapes preserve UTF-8 and surrogate pairs");
	auto large = json::Value::Parse("1e100", e);
	Check(large.AsInt(37) == 37 && std::isinf(large.AsFloat()), "safe bounded numeric conversions");
	json::Value::Parse(std::string(65, '[') + "0" + std::string(65, ']'), e);
	Check(!e.empty(), "deep JSON rejected before stack exhaustion");
	json::Value::Parse(std::string(1024 * 1024 + 1, ' '), e);
	Check(!e.empty(), "one MiB JSON input bound");
	std::string many = "[";
	for (int i = 0; i < 65536; ++i)
		many += (i ? ",0" : "0");
	many += ']';
	json::Value::Parse(many, e);
	Check(!e.empty(), "JSON value count bounded");
	for (const auto &extra : {R"("schemaVersion":2,)", R"("schemaVersion":1.00000000001,)", R"("schemaVersion":true,)",
							  R"("motion":{"gain":1e100},)", R"("motion":{"gain":true},)", R"("motion":[],)",
							  R"("motionGroups":{"a":{"turnLag":1e100}},)"})
		Check(!Parses("{" + std::string(extra) + R"("layers":[{"texture":"x"}]})"),
			  "reject unsupported version/nonfinite or untyped motion");
	for (const auto &extra :
		 {R"("depth":1e100,)", R"("opacity":true,)", R"("lighting":1,)", R"("breath":{"enabled":1},)"})
		Check(!Parses(R"({"layers":[{)" + std::string(extra) + R"("normalMap":"n","texture":"x"}]})"),
			  "typed finite layer fields");
	Check(!Parses(R"({"layers":[{"texture":"a\u0000b"}]})"), "NUL in resource path rejected");
	Check(Parses(R"({"schemaVersion":1,"layers":[{"texture":"x"}]})"), "explicit schema 1 accepted");
	std::string layers = R"({"layers":[)";
	for (int i = 0; i < 32; ++i)
		layers += (i ? "," : "") + std::string(R"({"texture":"x"})");
	Check(Parses(layers + "]}"), "32 layer maximum accepted");
	Check(!Parses(layers + R"(,{"texture":"x"}]})"), "33 layers rejected");
	const auto root =
		std::filesystem::temp_directory_path() /
		("native-overlays-hardening-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directories(root);
	struct Cleanup
	{
		std::filesystem::path path;
		~Cleanup()
		{
			std::error_code ec;
			std::filesystem::remove_all(path, ec);
		}
	} cleanup{root};
	const auto path = (root / "visor.json").string();
	std::ofstream(path) << valid;
	OverlayDefinition definition;
	Check(ReadDefinitionFile(path, definition, e), "bounded definition reader");
	Check(definition.layers[0].texture == (root / "a.dds").string(), "relative maps resolve against the definition");
	const auto glassPath = (root / "toadstorm.json").string();
	std::ofstream(glassPath) << R"({"layers":[{"texture":"lens.dds","glass":{"tintStrength":0.34,"rainStrength":1,"refractionPixels":8,"dropletsMap":"maps/drop.dds","rivuletsMap":"maps/riv.dds"}}]})";
	Check(ReadDefinitionFile(glassPath, definition, e), "glass data-map definition accepted");
	Check(definition.layers[0].glass.dropletsMap == (root / "maps/drop.dds").string() &&
			  definition.layers[0].glass.rivuletsMap == (root / "maps/riv.dds").string(),
		  "Toadstorm data maps resolve relative to the definition");
	Check(!Parses(R"({"layers":[{"texture":"x","glass":{"dropletsMap":"d.dds"}}]})"),
		  "dropletsMap without rivuletsMap rejected");
	Check(!Parses(R"({"layers":[{"texture":"x","normalMap":"n","glass":{"dropletsMap":"d.dds","rivuletsMap":"r.dds"}}]})"),
		  "glass data maps remain dedicated aperture-layer fields");
	Check(!Parses(R"({"layers":[{"texture":"x","glass":{"dropletsMap":"a\u0000b","rivuletsMap":"r.dds"}}]})"),
		  "control characters in glass data-map paths rejected");
	Check(!Parses(R"({"layers":[{"texture":"x","glass":{"dropletsMap":1,"rivuletsMap":"r.dds"}}]})"),
		  "glass data-map paths must be strings");
	Check(!ReadDefinitionFile((root / "missing").string(), definition, e) && !e.empty(),
		  "missing definition is an error");
	std::ofstream(root / "empty");
	Check(!ReadDefinitionFile((root / "empty").string(), definition, e), "empty file rejected");
	std::ofstream(root / "huge") << std::string(1024 * 1024 + 1, ' ');
	Check(!ReadDefinitionFile((root / "huge").string(), definition, e), "oversized definition rejected before read");
	DefinitionWorker worker;
	auto ticket = worker.Request(path);
	Check(ticket && Until([&] { return bool(worker.Peek(ticket)); }), "async CPU definition publication");
	auto result = worker.Peek(ticket);
	Check(result && result->error.empty() && result->definition.layers.size() == 1, "complete parsed immutable result");
	worker.Retire(ticket);
	Check(!worker.Peek(ticket) && worker.GetStats().jobs == 0, "retire releases the owned result");
	ticket = worker.Request((root / "missing").string());
	Check(Until([&] { return bool(worker.Peek(ticket)); }) && !worker.Peek(ticket)->error.empty(),
		  "worker publishes read errors");
	worker.Retire(ticket);
	std::promise<void> started, release;
	auto gate = release.get_future().share();
	DefinitionWorker blocked(
		[&](const std::string &)
		{
			started.set_value();
			gate.wait();
			return PreparedDefinition{};
		});
	const auto stale = blocked.Request("old");
	started.get_future().wait();
	blocked.CancelAll();
	release.set_value();
	Check(Until([&] { return !blocked.GetStats().inFlight; }) && !blocked.Peek(stale),
		  "session cancellation cannot publish stale definitions");
	std::promise<void> go;
	auto waiting = go.get_future().share();
	DefinitionWorker bounded(
		[&](const std::string &)
		{
			waiting.wait();
			return PreparedDefinition{};
		});
	std::uint64_t previous = 0;
	for (std::size_t i = 0; i < DefinitionWorker::kMaxJobs; ++i)
	{
		auto id = bounded.Request("x");
		Check(id > previous, "monotonic tickets");
		previous = id;
	}
	Check(bounded.Request("overflow") == 0 && bounded.GetStats().jobs == 16,
		  "ready/queued/in-flight tickets share a strict bound");
	bounded.CancelAll();
	go.set_value();
	bounded.Stop();
	Check(!bounded.Request("stopped"), "shutdown rejects work");
	DefinitionWorker throwing([](const std::string &) -> PreparedDefinition
							  { throw std::runtime_error("injected backend failure"); });
	ticket = throwing.Request("x");
	Check(Until([&] { return bool(throwing.Peek(ticket)); }) && !throwing.Peek(ticket)->error.empty(),
		  "backend exceptions become errors, not thread termination");
	MetricWindow metrics;
	metrics.Add(-1);
	metrics.Add(std::numeric_limits<double>::infinity());
	Check(metrics.Get().total == 0, "invalid timings ignored");
	for (int i = 1; i <= 300; ++i)
		metrics.Add(i);
	const auto stats = metrics.Get();
	Check(stats.total == 300 && stats.recent == 256 && stats.last == 300 && stats.max == 300,
		  "bounded recent timing ring with lifetime count");
	Check(stats.mean == 172.5 && stats.p95 == 288, "timing mean and nearest-rank p95");
	std::mt19937 random(0x4711);
	for (int i = 0; i < 10000; ++i)
	{
		auto mutated = valid;
		mutated[random() % mutated.size()] = static_cast<char>(random() % 128);
		OverlayDefinition d;
		ParseOverlay(mutated, d, e);
	}
	std::cout << "hardening: " << checks << " checks, " << failures << " failures; 10000 mutated JSON inputs\n";
	return failures ? 1 : 0;
}
