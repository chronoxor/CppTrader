// Configuration specialization on three Nasdaq ITCH streams.
#include "replay.h"
#include "scenario_kernels.h"
#include "trader/providers/nasdaq/itch_handler.h"

#include <bit>
#include <filesystem>
#include <iostream>
#include <numeric>

namespace {
using namespace CppTrader::ITCH;
using namespace RuntimeDeoptResearchBenchmark;
using namespace RuntimeDeoptResearchScenarios;
namespace fs = std::filesystem;

bool Interested(Stream stream, uint8_t type)
{
    if (stream == Stream::Adds) return type == 'A' || type == 'F';
    if (stream == Stream::Participants) return type == 'L';
    return type == (stream == Stream::Crosses ? 'Q' : 'I');
}

template<class Receiver>
class Feed final : public ITCHHandler
{
public:
    explicit Feed(Receiver& receiver) : _receive(receiver) {}
    size_t index = 0;
private:
    Receiver& _receive;
    template<class Add> bool OrderAdded(const Add& m)
    {
        _receive(Update{index, m.Timestamp, m.Shares, m.Price, m.StockLocate, m.BuySellIndicator});
        return true;
    }
    bool onMessage(const AddOrderMessage& m) override { return OrderAdded(m); }
    bool onMessage(const AddOrderMPIDMessage& m) override { return OrderAdded(m); }
    bool onMessage(const CrossTradeMessage& m) override
    {
        _receive(Update{index, m.Timestamp, m.Shares, m.CrossPrice, m.StockLocate, m.CrossType});
        return true;
    }
    bool onMessage(const MarketParticipantPositionMessage& m) override
    {
        _receive(Update{index, m.Timestamp, 0, 0, m.StockLocate, m.MarketParticipantState,
                        ParticipantId(std::string_view(m.MPID, 4))});
        return true;
    }
    bool onMessage(const NOIIMessage& m) override
    {
        _receive(Update{index, m.Timestamp, m.PairedShares, m.CurrentReferencePrice, m.StockLocate, m.CrossType});
        return true;
    }
};

template<class Receiver, class AcceptFrame>
void WireFrame(Input& input, size_t index, Stream stream, Feed<Receiver>& feed, AcceptFrame accept)
{
    const auto frame = input.frames[index];
    auto* bytes = input.bytes.data() + frame.offset;
    if (!Interested(stream, *bytes) || !accept(bytes)) return;
    feed.index = index;
    if (!feed.ProcessMessage(bytes, frame.size)) throw std::runtime_error("ITCH decoder rejected frame " + std::to_string(index));
}

struct Data
{
    Input input;
    std::array<std::vector<Update>, 4> updates;
    explicit Data(const std::string& path) : input(LoadInput(path))
    {
        for (Stream stream : {Stream::Adds, Stream::Crosses, Stream::Imbalances, Stream::Participants})
        {
            auto& rows = updates[static_cast<size_t>(stream)];
            size_t expected = 0;
            for (auto [type, count] : input.types) if (Interested(stream, type)) expected += count;
            rows.reserve(expected);
            auto append = [&](const Update& u) { rows.push_back(u); };
            Feed feed(append);
            for (size_t i = 0; i < input.frames.size(); ++i) WireFrame(input, i, stream, feed, [](const uint8_t*) { return true; });
            if (rows.size() != expected) throw std::runtime_error("Missing decoded updates");
        }
    }
};

struct Selection
{
    size_t profile;
    Settings settings;
};

std::vector<Selection> LoadSelections(const std::string& path)
{
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Cannot open profile configuration: " + path);
    std::vector<Selection> selected;
    std::array<bool, std::size(profiles)> seen{};
    std::string line;
    while (std::getline(input, line))
    {
        std::istringstream tokens(line.substr(0, line.find('#')));
        std::string name, number;
        if (!(tokens >> name)) continue;
        const auto it = std::find_if(std::begin(profiles), std::end(profiles), [&](auto p) { return name == p.name; });
        if (it == std::end(profiles) || !(tokens >> number)) throw std::runtime_error("Invalid profile: " + line);
        const size_t index = static_cast<size_t>(it - profiles);
        Settings settings;
        settings.value = Number(number);
        if (seen[index] || settings.value != it->argument) throw std::runtime_error("Duplicate or mismatched static profile: " + name);
        if (it->operation == Operation::Watch)
            for (size_t i = 0; i < settings.value; ++i)
            {
                if (!(tokens >> number)) throw std::runtime_error("Missing watchlist symbol");
                auto id = Number(number);
                if (id != watchlist[i]) throw std::runtime_error("Watchlist differs from static profile");
                settings.symbols[i] = static_cast<uint16_t>(id);
            }
        if (it->operation == Operation::Participant)
            for (size_t i = 0; i < settings.value; ++i)
            {
                if (!(tokens >> number) || number != participants[i]) throw std::runtime_error("MPID list differs from static profile");
                settings.mpids[i] = ParticipantId(number);
            }
        if (tokens >> number) throw std::runtime_error("Unexpected profile field: " + number);
        seen[index] = true;
        selected.push_back({index, settings});
    }
    if (input.bad() || selected.empty()) throw std::runtime_error("Empty or unreadable profile configuration");
    return selected;
}

void List(bool filters_only)
{
    for (const Profile& p : profiles)
    {
        if (filters_only && !CanFilterBeforeDecode(p.operation)) continue;
        std::cout << p.name << ' ' << p.argument;
        if (p.operation == Operation::Watch)
            for (size_t i = 0; i < p.argument; ++i) std::cout << ' ' << watchlist[i];
        if (p.operation == Operation::Participant)
            for (size_t i = 0; i < p.argument; ++i) std::cout << ' ' << participants[i];
        std::cout << '\n';
    }
}

struct Options
{
    std::string input, config, output, stage = "all";
    size_t block = 0, burst = 32, passes = 2;
    bool dump = false;
    int cpu = -1;
};

Options Parse(int argc, char** argv)
{
    Options o;
    for (int i = 1; i < argc; ++i)
    {
        const std::string key = argv[i];
        if (key == "--dump") { o.dump = true; continue; }
        if (++i == argc) throw std::runtime_error("Missing value for " + key);
        const std::string value = argv[i];
        if (key == "--input") o.input = value;
        else if (key == "--config") o.config = value;
        else if (key == "--output") o.output = value;
        else if (key == "--block") o.block = Number(value);
        else if (key == "--burst") o.burst = Number(value);
        else if (key == "--passes") o.passes = Number(value);
        else if (key == "--stage") o.stage = value;
        else if (key == "--cpu")
        {
            const auto cpu = Number(value);
            if (cpu > INT32_MAX) throw std::runtime_error("CPU out of range");
            o.cpu = static_cast<int>(cpu);
        }
        else throw std::runtime_error("Unknown option: " + key);
    }
    if (o.input.empty() || o.config.empty() || o.output.empty() || o.burst < 2 || !o.passes ||
        (o.stage != "all" && o.stage != "wire" && o.stage != "decoded"))
        throw std::runtime_error("Expected --input FILE --config FILE --output DIR [--stage all|wire|decoded] [--burst N>=2] [--passes N>=1]");
    return o;
}

void Verify(const Output& expected, const Output& actual)
{
    if (expected.count != actual.count || !std::equal(expected.events.begin(), expected.events.begin() + expected.count,
                                                      actual.events.begin()) || expected.quotes != actual.quotes)
        throw std::runtime_error("Publication sequence or per-symbol state mismatch");
}

// Canonical little-endian representation for the independent fixture and cross-platform comparison.
uint64_t Fingerprint(const Output& out, const fs::path& path, bool dump)
{
    uint64_t hash = 14695981039346656037ULL;
    std::ofstream file;
    if (dump) file.open(path, std::ios::binary);
    for (size_t i = 0; i < out.count; ++i)
    {
        const auto& e = out.events[i];
        for (const auto word : {e.message, e.symbol, e.destination, e.value, e.quantity})
            for (unsigned shift = 0; shift < 64; shift += 8)
            {
                const uint8_t byte = static_cast<uint8_t>(word >> shift);
                hash = (hash ^ byte) * 1099511628211ULL;
                if (dump) file.put(static_cast<char>(byte));
            }
    }
    if (dump)
    {
        file.close();
        if (!file) throw std::runtime_error("Cannot write oracle output");
    }
    return hash;
}

struct Logs
{
    explicit Logs(const fs::path& dir) : rows(dir / "runs.jsonl"), hist(dir / "histograms.csv")
    {
        hist << "profile,stage,variant,metric,ns,count\n";
    }
    void Close()
    {
        rows.close();
        hist.close();
        if (!rows || !hist) throw std::runtime_error("Cannot write scenario reports");
    }
    std::ofstream rows, hist;
};

std::string Distribution(Logs& logs, const std::string& labels, std::vector<uint64_t>& samples)
{
    auto stats = Stats(samples); // Sorts in place.
    for (size_t i = 0; i < samples.size();)
    {
        size_t end = i + 1;
        while (end < samples.size() && samples[end] == samples[i]) ++end;
        logs.hist << labels << ',' << samples[i] << ',' << end - i << '\n';
        i = end;
    }
    return stats;
}

template<class Step>
uint64_t Measure(size_t count, size_t span, Step step, Output& out, std::vector<uint64_t>& samples, bool batches)
{
    out.Reset();
    samples.clear();
    const auto begin = Now();
    if (span == 0)
    {
        for (size_t i = 0; i < count; ++i) step(i);
    }
    else
    {
        for (size_t first = 0; first < count;)
        {
            const size_t end = first + std::min(span, count - first);
            const auto start = Now();
            if (batches)
            {
                for (size_t i = first; i < end; ++i) step(i);
                if (end - first == span) samples.push_back(Now() - start);
            }
            else
            {
                for (size_t i = first; i < end; ++i)
                {
                    const size_t before = out.count;
                    step(i);
                    if (out.count != before) samples.push_back(Now() - start);
                }
            }
            first = end;
        }
    }
    return Now() - begin;
}

struct Trial
{
    Data& data;
    const Options& options;
    const Profile& profile;
    const Plan& plan;
    const Output& reference;
    Output& scratch;
    Logs& logs;
    const std::string& fingerprint;
    size_t publishing;
};

template<Operation op, Mode mode, uint64_t fixed = 0>
void Benchmark(Trial& t, std::string_view stage, const char* variant)
{
    const auto& rows = t.data.updates[static_cast<size_t>(t.profile.stream)];
    const size_t count = stage != "decoded" ? t.data.input.frames.size() : rows.size();
    std::vector<uint64_t> samples(std::max(t.publishing, count / t.options.burst));
    auto consume = [&](const Update& u) { Process<op, mode, fixed>(u, t.plan, t.scratch); };
    Feed feed(consume);
    const auto replay = [&](size_t span, bool batches = false)
    {
        uint64_t ns;
        if (stage == "decoded")
            ns = Measure(count, span, [&](size_t i) { consume(rows[i]); }, t.scratch, samples, batches);
        else if (stage == "wire")
        {
            const auto step = [&](size_t i) {
                WireFrame(t.data.input, i, t.profile.stream, feed, [](const uint8_t*) { return true; });
            };
            ns = Measure(count, span, step, t.scratch, samples, batches);
        }
        else
        {
            if constexpr (CanFilterBeforeDecode(op))
            {
                auto publish = [&](const Update& u) { PublishAccepted<op>(u, t.scratch); };
                Feed subscribed(publish);
                const auto accept = [&](const uint8_t* bytes)
                {
                    // LoadInput validated the frame type and exact length before replay.
                    uint32_t key;
                    if constexpr (op == Operation::Watch) key = (static_cast<uint32_t>(bytes[1]) << 8) | bytes[2];
                    else if constexpr (op == Operation::CrossType) key = bytes[48]; // I.CrossType
                    else key = ParticipantId(std::string_view(reinterpret_cast<const char*>(bytes + 11), 4)); // L.MPID
                    return Accept<op, mode, fixed>(key, t.plan);
                };
                const auto step = [&](size_t i) { WireFrame(t.data.input, i, t.profile.stream, subscribed, accept); };
                ns = Measure(count, span, step, t.scratch, samples, batches);
            }
            else throw std::logic_error("No wire predicate for this workload");
        }
        Verify(t.reference, t.scratch);
        if (span && samples.size() != (batches ? count / span : t.publishing)) throw std::runtime_error("Wrong number of publishing messages");
        return ns;
    };
    replay(0); // Same warmup for every implementation.
    uint64_t elapsed = 0;
    for (size_t i = 0; i < t.options.passes; ++i) elapsed += replay(0);
    const auto prefix = std::string(t.profile.name) + ',' + std::string(stage) + ',' + variant + ',';
    replay(1);
    const auto single = Distribution(t.logs, prefix + "single", samples);
    replay(t.options.burst);
    const auto burst = Distribution(t.logs, prefix + "burst", samples);
    replay(t.options.burst, true);
    const auto batch = Distribution(t.logs, prefix + "batch", samples);
    t.logs.rows << "{\"profile\":" << Quote(std::string(t.profile.name)) << ",\"stage\":" << Quote(std::string(stage))
        << ",\"variant\":" << Quote(variant) << ",\"messages\":" << count << ",\"updates\":" << rows.size()
        << ",\"publishing_messages\":" << t.publishing << ",\"events\":" << t.reference.count
        << ",\"events_fnv1a64\":" << Quote(t.fingerprint) << ",\"elapsed_ns\":" << elapsed
        << ",\"passes\":" << t.options.passes << ",\"burst_size\":" << t.options.burst
        << ",\"batch\":" << batch << ",\"single\":" << single << ",\"burst\":" << burst << "}\n";
}

template<size_t index>
void RunProfile(Data& data, const Selection& selected, const Options& options, Logs& logs)
{
    constexpr auto p = profiles[index];
    const Plan plan(selected.settings, p.operation);
    const auto& rows = data.updates[static_cast<size_t>(p.stream)];
    constexpr size_t fanout = p.operation == Operation::Fanout ? std::popcount(p.argument) : 1;
    if (rows.size() > std::numeric_limits<size_t>::max() / fanout) throw std::runtime_error("Too many updates");
    Output reference(rows.size() * fanout, p.operation == Operation::Changes);
    for (const auto& u : rows) Process<p.operation, Mode::Runtime>(u, plan, reference);
    size_t publishing = 0;
    for (size_t i = 0; i < reference.count; ++i)
        if (i == 0 || reference.events[i].message != reference.events[i - 1].message) ++publishing;
    const auto fingerprint = Hex(Fingerprint(reference, fs::path(options.output) / (std::string(p.name) + ".bin"), options.dump));
    Output scratch(reference.events.size(), p.operation == Operation::Changes);
    Trial trial{data, options, p, plan, reference, scratch, logs, fingerprint, publishing};
    // Williams order: every position and every immediate predecessor once per four blocks.
    constexpr int sequence[] = {0, 1, 3, 2};
    constexpr size_t stages = CanFilterBeforeDecode(p.operation) ? 3 : 2;
    constexpr std::array<std::string_view, 3> stage_names{"wire", "decoded", "pushed"};
    for (size_t stage_index = 0; stage_index < stages; ++stage_index)
    {
        const size_t offset = ((options.block / stages) % 2 && stages == 3) ? stages - 1 - stage_index : stage_index;
        const auto stage = stage_names[(offset + options.block % stages) % stages];
        if (options.stage != "all" && stage != options.stage) continue;
        for (int position : sequence)
        {
            switch ((position + options.block % 4) % 4)
            {
                case 0: Benchmark<p.operation, Mode::Runtime>(trial, stage, "runtime"); break;
                case 1: Benchmark<p.operation, Mode::Runtime>(trial, stage, "repeat"); break;
                case 2: Benchmark<p.operation, Mode::Prepared>(trial, stage, "prepared"); break;
                case 3: Benchmark<p.operation, Mode::Static, p.argument>(trial, stage, "static"); break;
            }
        }
    }
}

template<size_t... indexes>
constexpr auto Runners(std::index_sequence<indexes...>)
{
    return std::array{&RunProfile<indexes>...};
}

int Main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--list") { List(false); return 0; }
    if (argc == 2 && std::string_view(argv[1]) == "--list-filters") { List(true); return 0; }
    const auto options = Parse(argc, argv);
    PinCpu(options.cpu);
    auto selected = LoadSelections(options.config);
    std::rotate(selected.begin(), selected.begin() + options.block % selected.size(), selected.end());
    const fs::path dir(options.output);
    if (fs::exists(dir) && !fs::is_empty(dir)) throw std::runtime_error("Choose a fresh output directory");
    fs::create_directories(dir);
    Data data(options.input);
    Logs logs(dir);
    std::vector<uint64_t> calibration(10000);
    for (auto& sample : calibration) { const auto begin = Now(); sample = Now() - begin; }
    std::ofstream metadata(dir / "metadata.json");
    metadata << "{\"cpu\":" << options.cpu << ",\"compiler\":" << Quote(
#ifdef __VERSION__
        __VERSION__
#else
        "unknown"
#endif
        ) << ",\"frames\":" << data.input.frames.size() << ",\"input_fnv1a64\":" << Quote(Hex(data.input.hash))
        << ",\"clock_pair_ns\":" << Stats(calibration) << "}\n";
    metadata.close();
    if (!metadata) throw std::runtime_error("Cannot write metadata");
    constexpr auto run = Runners(std::make_index_sequence<std::size(profiles)>{});
    for (const auto& selection : selected) run[selection.profile](data, selection, options, logs);
    logs.Close();
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    try { return Main(argc, argv); }
    catch (const std::exception& e) { std::cerr << "scenarios: " << e.what() << '\n'; return 1; }
}
