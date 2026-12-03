/*!
    \file order_book_benchmark.cpp
    \brief In-memory ITCH replay: runtime versus compile-time configuration.
    \copyright MIT License
*/

#include "benchmark_handlers.h"
#include "book_trace.h"
#include "replay.h"
#include "trader/matching/market_manager.h"
#include "trader/providers/nasdaq/itch_handler.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#ifdef __linux__
#include <sched.h>
#endif

namespace {
using namespace CppTrader::Matching;
using namespace CppTrader::ITCH;
using namespace RuntimeDeoptResearchBenchmark;
enum class Streams { Book, Crosses, BookAndCrosses };
enum class Ingress { Full, List, Table, Bound, LocalList };
enum class Consumer { Bbo, Levels };
struct Config
{
    Consumer consumer;
    bool publish_executions;
    Streams streams = Streams::Book;
    bool operator==(const Config&) const = default;
};

#include "specialization_build_config.h"

std::string Trim(const std::string& text)
{
    const auto begin = text.find_first_not_of(" \t\r\n");
    return (begin == std::string::npos) ? "" : text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
}

Config LoadConfig(const std::string& path)
{
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Cannot open config: " + path);
    Config result{Consumer::Bbo, false};
    bool seen_consumer = false, seen_executions = false, seen_streams = false;
    std::string line;
    while (std::getline(file, line))
    {
        line = Trim(line.substr(0, line.find('#')));
        if (line.empty()) continue;
        const auto separator = line.find('=');
        if (separator == std::string::npos) throw std::runtime_error("Invalid config entry: " + line);
        const auto key = Trim(line.substr(0, separator));
        const auto value = Trim(line.substr(separator + 1));
        if ((key == "consumer") && !seen_consumer && ((value == "bbo") || (value == "levels")))
        {
            result.consumer = (value == "bbo") ? Consumer::Bbo : Consumer::Levels;
            seen_consumer = true;
        }
        else if ((key == "publish_executions") && !seen_executions && ((value == "true") || (value == "false")))
        {
            result.publish_executions = (value == "true");
            seen_executions = true;
        }
        else if ((key == "streams") && !seen_streams)
        {
            if (value == "book") result.streams = Streams::Book;
            else if (value == "crosses") result.streams = Streams::Crosses;
            else if (value == "book_and_crosses") result.streams = Streams::BookAndCrosses;
            else throw std::runtime_error("Invalid streams: " + value);
            seen_streams = true;
        }
        else throw std::runtime_error("Unknown, duplicate or invalid config entry: " + line);
    }
    if (file.bad() || !seen_consumer || !seen_executions)
        throw std::runtime_error("Incomplete config: " + path);
    return result;
}

#ifndef RUNTIME_DEOPT_RESEARCH_VARIANT_direct
std::unique_ptr<MarketHandler> MakeHandler(Config config, Sink& sink)
{
    if (config.consumer == Consumer::Bbo) return std::make_unique<BboHandler>(sink, config.publish_executions);
    return std::make_unique<LevelHandler>(sink, config.publish_executions);
}
#endif

class FeedHandler final : public ITCHHandler
{
public:
    FeedHandler(MarketManager& market, Sink& sink, Streams streams) : _market(market), _sink(sink), _streams(streams) {}
private:
    MarketManager& _market;
    Sink& _sink;
    Streams _streams;

    bool onMessage(const CrossTradeMessage& msg) override
    {
        if (_streams != Streams::Book)
            _sink.Emit({0, 6, msg.StockLocate, static_cast<uint8_t>(msg.CrossType), msg.CrossPrice,
                msg.Shares, 0, 0, 0, msg.MatchNumber});
        return true;
    }

    bool Check(ErrorCode code)
    {
        if (code != ErrorCode::OK)
            throw std::runtime_error("Market operation failed, code " + std::to_string(static_cast<int>(code)));
        return true;
    }
    bool onMessage(const StockDirectoryMessage& msg) override
    {
        if (_streams == Streams::Crosses) return true;
        Symbol symbol(msg.StockLocate, msg.Stock);
        Check(_market.AddSymbol(symbol));
        return Check(_market.AddOrderBook(symbol));
    }
    bool onMessage(const AddOrderMessage& msg) override
    {
        if (_streams == Streams::Crosses) return true;
        if ((msg.BuySellIndicator != 'B') && (msg.BuySellIndicator != 'S')) throw std::runtime_error("Invalid order side");
        return Check(_market.AddOrder(Order::Limit(msg.OrderReferenceNumber, msg.StockLocate,
            (msg.BuySellIndicator == 'B') ? OrderSide::BUY : OrderSide::SELL, msg.Price, msg.Shares)));
    }
    bool onMessage(const AddOrderMPIDMessage& msg) override
    {
        if (_streams == Streams::Crosses) return true;
        if ((msg.BuySellIndicator != 'B') && (msg.BuySellIndicator != 'S')) throw std::runtime_error("Invalid order side");
        return Check(_market.AddOrder(Order::Limit(msg.OrderReferenceNumber, msg.StockLocate,
            (msg.BuySellIndicator == 'B') ? OrderSide::BUY : OrderSide::SELL, msg.Price, msg.Shares)));
    }
    bool onMessage(const OrderExecutedMessage& msg) override { return (_streams == Streams::Crosses) || Check(_market.ExecuteOrder(msg.OrderReferenceNumber, msg.ExecutedShares)); }
    bool onMessage(const OrderExecutedWithPriceMessage& msg) override { return (_streams == Streams::Crosses) || Check(_market.ExecuteOrder(msg.OrderReferenceNumber, msg.ExecutionPrice, msg.ExecutedShares)); }
    bool onMessage(const OrderCancelMessage& msg) override { return (_streams == Streams::Crosses) || Check(_market.ReduceOrder(msg.OrderReferenceNumber, msg.CanceledShares)); }
    bool onMessage(const OrderDeleteMessage& msg) override { return (_streams == Streams::Crosses) || Check(_market.DeleteOrder(msg.OrderReferenceNumber)); }
    bool onMessage(const OrderReplaceMessage& msg) override { return (_streams == Streams::Crosses) || Check(_market.ReplaceOrder(msg.OriginalOrderReferenceNumber, msg.NewOrderReferenceNumber, msg.Price, msg.Shares)); }
    bool onMessage(const UnknownMessage&) override { return false; }
};

// Canonical public state: symbols, every level and its FIFO order list, cached
// BBO and every order field. No pointers, allocation layout or hash-table order.
std::vector<uint64_t> Snapshot(const MarketManager& market)
{
    std::vector<uint64_t> state;
    for (const auto* symbol : market.symbols())
    {
        if (!symbol) continue;
        state.insert(state.end(), {1, symbol->Id});
        for (unsigned char byte : symbol->Name) state.push_back(byte);
    }
    for (const auto* book : market.order_books())
    {
        if (!book) continue;
        const auto* bid = book->best_bid();
        const auto* ask = book->best_ask();
        state.insert(state.end(), {2, book->symbol().Id, bid ? 1ULL : 0ULL, bid ? bid->Price : 0,
            ask ? 1ULL : 0ULL, ask ? ask->Price : 0});
        for (const auto* levels : {&book->bids(), &book->asks(), &book->buy_stop(), &book->sell_stop(),
                                 &book->trailing_buy_stop(), &book->trailing_sell_stop()})
        {
            state.insert(state.end(), {3, levels->size()});
            for (const auto& level : *levels)
            {
                state.insert(state.end(), {static_cast<uint64_t>(level.Type), level.Price, level.TotalVolume,
                    level.HiddenVolume, level.VisibleVolume, level.Orders, level.OrderList.size()});
                for (const auto& order : level.OrderList) state.push_back(order.Id);
            }
        }
    }
    std::vector<const Order*> orders;
    for (const auto& entry : market.orders()) orders.push_back(entry.second);
    std::sort(orders.begin(), orders.end(), [](const auto* lhs, const auto* rhs) { return lhs->Id < rhs->Id; });
    for (const auto* order : orders)
        state.insert(state.end(), {4, order->Id, order->SymbolId, static_cast<uint64_t>(order->Type),
            static_cast<uint64_t>(order->Side), order->Price, order->StopPrice, order->Quantity,
            order->ExecutedQuantity, order->LeavesQuantity, static_cast<uint64_t>(order->TimeInForce),
            order->MaxVisibleQuantity, order->Slippage, static_cast<uint64_t>(order->TrailingDistance),
            static_cast<uint64_t>(order->TrailingStep)});
    return state;
}

struct Result
{
    std::vector<Event> events;
    std::vector<uint64_t> state;
    std::vector<uint64_t> samples;
    uint64_t elapsed_ns = 0;
};

// A stock directory is a dependency of book reconstruction even though it emits no event.
constexpr bool Subscribed(Streams streams, uint8_t type)
{
    switch (type)
    {
        case 'Q': return streams != Streams::Book;
        case 'R': case 'A': case 'F': case 'E': case 'C': case 'X': case 'D': case 'U':
            return streams != Streams::Crosses;
        default: return false;
    }
}

struct TypeList
{
    std::array<uint8_t, 256> bytes{};
    size_t size = 0;
    bool Contains(uint8_t type) const { return std::memchr(bytes.data(), type, size) != nullptr; }
};

constexpr TypeList TypesFor(Streams streams)
{
    TypeList list;
    for (size_t i = 0; i < list.bytes.size(); ++i)
        if (Subscribed(streams, static_cast<uint8_t>(i))) list.bytes[list.size++] = static_cast<uint8_t>(i);
    return list;
}

constexpr std::array type_lists = {TypesFor(Streams::Book), TypesFor(Streams::Crosses), TypesFor(Streams::BookAndCrosses)};

[[noreturn]] void ReplayFailed(size_t index)
{
    throw std::runtime_error("Replay failed at message " + std::to_string(index));
}

template <class Accept>
void RunFrames(Input& input, FeedHandler& feed, Sink& sink, Result& result,
               size_t prefix, size_t sample_span, bool burst_publications, Accept accept)
{
    const auto process = [&](size_t i)
    {
        const auto& frame = input.frames[i];
        auto* data = input.bytes.data() + frame.offset;
        if (!accept(data)) return;
        sink.message = i;
        if (!feed.ProcessMessage(data, frame.size)) ReplayFailed(i);
    };
    for (size_t i = 0; i < prefix; ++i) process(i);
    size_t samples = 0;
    const auto begin = Now();
    if (sample_span == 0)
    {
        for (size_t i = prefix; i < input.frames.size(); ++i) process(i);
    }
    else if (sample_span == 1)
    {
        for (size_t i = prefix; i < input.frames.size(); ++i)
        {
            const auto start = Now();
            process(i);
            result.samples[samples++] = Now() - start;
        }
    }
    else
    {
        for (size_t first = prefix; first < input.frames.size();)
        {
            const size_t last = first + std::min(sample_span, input.frames.size() - first);
            const auto start = Now();
            if (burst_publications)
            {
                for (size_t i = first; i < last; ++i)
                {
                    const size_t before = sink.count;
                    process(i);
                    if (sink.count != before) result.samples[samples++] = Now() - start;
                }
            }
            else
            {
                for (size_t i = first; i < last; ++i) process(i);
                result.samples[samples++] = Now() - start;
            }
            first = last;
        }
    }
    result.elapsed_ns = Now() - begin;
    result.samples.resize(samples);
}

Result Replay(Input& input, Config config, size_t capacity, size_t sample_span, size_t prefix, Ingress ingress, bool burst_publications = false)
{
    Sink sink(capacity);
#ifdef RUNTIME_DEOPT_RESEARCH_VARIANT_direct
    auto handler = std::make_unique<DirectLevelHandler>(sink, config.publish_executions);
#else
    auto handler = MakeHandler(config, sink);
#endif
    MarketManager market(*handler);
    FeedHandler feed(market, sink, config.streams);
    Result result;
    // At most one burst timestamp per publishing message, even if it emits several events.
    if (burst_publications) result.samples.resize(std::min(capacity, input.frames.size() - prefix));
    else if (sample_span) result.samples.resize(1 + (input.frames.size() - prefix - 1) / sample_span);
    const auto run = [&](auto accept) { RunFrames(input, feed, sink, result, prefix, sample_span, burst_publications, accept); };
    if (ingress == Ingress::Full)
        run([](const uint8_t*) { return true; });
    else if (ingress == Ingress::List)
    {
        const auto& list = type_lists[static_cast<size_t>(config.streams)];
        run([&](const uint8_t* data) { return list.Contains(*data); });
    }
#ifndef RUNTIME_DEOPT_RESEARCH_VARIANT_runtime
    else if (ingress == Ingress::LocalList)
    {
        constexpr auto& list = type_lists[static_cast<size_t>(build::config.streams)];
        run([](const uint8_t* data) { return list.Contains(*data); });
    }
#endif
    else if (ingress == Ingress::Table)
    {
        std::array<bool, 256> table;
        for (size_t i = 0; i < table.size(); ++i) table[i] = Subscribed(config.streams, static_cast<uint8_t>(i));
        run([&](const uint8_t* data) { return table[*data]; });
    }
    else
    {
        switch (config.streams)
        {
            case Streams::Book: run([](const uint8_t* p) { return Subscribed(Streams::Book, *p); }); break;
            case Streams::Crosses: run([](const uint8_t* p) { return Subscribed(Streams::Crosses, *p); }); break;
            case Streams::BookAndCrosses: run([](const uint8_t* p) { return Subscribed(Streams::BookAndCrosses, *p); }); break;
        }
    }
    sink.events.resize(sink.count);
    result.events = std::move(sink.events);
    result.state = Snapshot(market); // Outside all measured intervals, before destruction.
    return result;
}

#ifdef RUNTIME_DEOPT_RESEARCH_VARIANT_runtime
// UpdateLevel calls onUpdateOrderBook exactly once, including off-top updates.
class TraceHandler final : public MarketHandler
{
public:
    TraceHandler(const Sink& sink, std::vector<FrameActivity>& frames) : _sink(sink), _frames(frames) {}
private:
    const Sink& _sink;
    std::vector<FrameActivity>& _frames;
    void onUpdateOrderBook(const OrderBook&, bool top) override
    {
        auto& frame = _frames[_sink.message];
        ++frame.level_calls;
        frame.top_calls += top;
    }
};

void Diagnose(Input& input, Config config, const Result& reference, size_t first,
              const std::string& path, const std::string& identity)
{
    std::vector<FrameActivity> frames(input.frames.size());
    Sink sink(reference.events.size());
    TraceHandler trace(sink, frames);
    MarketManager market(trace);
    FeedHandler feed(market, sink, config.streams);
    for (size_t i = 0; i < input.frames.size(); ++i)
    {
        const auto frame = input.frames[i];
        sink.message = i;
        if (!feed.ProcessMessage(input.bytes.data() + frame.offset, frame.size)) ReplayFailed(i);
    }
    if (Snapshot(market) != reference.state) throw std::runtime_error("Diagnostic replay changed book state");
    WriteLevelTrace(path, identity, frames, first);
}
#endif

void CheckEqual(const Result& expected, const Result& actual)
{
    if (expected.events != actual.events) throw std::runtime_error("Output events differ between replays");
    if (expected.state != actual.state) throw std::runtime_error("Final public book state differs between replays");
}

std::vector<uint64_t> EventWords(const std::vector<Event>& events)
{
    std::vector<uint64_t> words;
    words.reserve(events.size() * 10);
    for (const auto& event : events)
        words.insert(words.end(), {event.message, event.kind, event.symbol, event.side, event.price,
            event.quantity, event.orders, event.ask_price, event.ask_quantity, event.order_id});
    return words;
}

std::vector<uint8_t> Encode(const std::vector<uint64_t>& words)
{
    std::vector<uint8_t> bytes;
    bytes.reserve(words.size() * 8);
    for (uint64_t word : words)
        for (int shift = 0; shift < 64; shift += 8) bytes.push_back(static_cast<uint8_t>(word >> shift));
    return bytes;
}

void WriteBytes(const std::string& path, const std::vector<uint8_t>& bytes)
{
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    if (!stream) throw std::runtime_error("Cannot write: " + path);
}

std::string Distributions(const Input& input, const Result& result, size_t prefix, const std::filesystem::path& path,
                          std::vector<uint64_t> burst_times, bool measured_bursts,
                          const std::vector<FrameActivity>& activity)
{
    std::map<std::string, std::vector<uint64_t>> groups;
    groups["all"] = result.samples;
    auto& publishing = groups["publishing"];
    uint64_t previous = std::numeric_limits<uint64_t>::max();
    for (const auto& event : result.events)
    {
        if (event.message >= prefix && event.message != previous)
            publishing.push_back(result.samples[event.message - prefix]);
        previous = event.message;
    }
    if (measured_bursts)
    {
        if (publishing.size() != burst_times.size()) throw std::runtime_error("Missing burst publication samples");
        groups["burst_to_publication"] = std::move(burst_times);
    }
    for (size_t i = prefix; i < input.frames.size(); ++i)
    {
        const char type = static_cast<char>(input.bytes[input.frames[i].offset]);
        groups[std::string("type_") + type].push_back(result.samples[i - prefix]);
        if (IsBookOperation(type)) groups["book"].push_back(result.samples[i - prefix]);
        if (!activity.empty())
        {
            const auto& frame = activity[i - prefix];
            if (frame.level_calls)
            {
                const auto ns = result.samples[i - prefix];
                groups["update_level"].push_back(ns);
                groups[frame.top_calls ? "update_level_top" : "update_level_deep_only"].push_back(ns);
                if (!frame.publications) groups["update_level_unpublished"].push_back(ns);
            }
        }
    }
    std::ofstream csv(path);
    csv << "group,latency_ns,count\n";
    std::ostringstream json;
    json << '{';
    bool first = true;
    for (auto& [name, values] : groups)
    {
        if (!first) json << ',';
        first = false;
        json << Quote(name) << ':' << Stats(values);
        for (size_t i = 0; i < values.size();)
        {
            size_t end = i + 1;
            while ((end < values.size()) && (values[end] == values[i])) ++end;
            csv << name << ',' << values[i] << ',' << end - i << '\n';
            i = end;
        }
    }
    csv.close();
    if (!csv) throw std::runtime_error("Cannot write histogram");
    json << '}';
    return json.str();
}

struct Options
{
    std::string input, config, output = "specialization-results";
    size_t repeat = 3, warmup = 1, prefix = 0, throughput_replays = 1, batch_size = 0;
    std::optional<size_t> end_message;
    std::string level_trace;
    bool diagnose = false;
    Ingress ingress = Ingress::Full;
    std::string ingress_name = "full";
    bool verify_only = false;
    int cpu = -1;
};

Options Parse(int argc, char** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i)
    {
        const std::string key = argv[i];
        if (key == "--verify-only") { options.verify_only = true; continue; }
#ifdef RUNTIME_DEOPT_RESEARCH_VARIANT_runtime
        if (key == "--diagnose-levels") { options.diagnose = true; continue; }
#endif
        if (key == "--help")
        {
            std::cout << "--input FILE [--config FILE] --output DIR [--repeat 3] [--warmup 1]\n"
                         "[--ingress full|list|table|bound|local-list] [--batch-size N] [--warmup-messages 0] [--throughput-replays 1] [--cpu LINUX_CPU] [--end-message EXCLUSIVE] [--level-trace FILE] [--verify-only]\n"
                         "runtime: [--diagnose-levels]\n";
            std::exit(0);
        }
        if (++i == argc) throw std::runtime_error("Missing value for " + key);
        const std::string value = argv[i];
        if (key == "--input") options.input = value;
        else if (key == "--config") options.config = value;
        else if (key == "--output") options.output = value;
        else if (key == "--repeat") options.repeat = Number(value);
        else if (key == "--warmup") options.warmup = Number(value);
        else if (key == "--end-message") options.end_message = Number(value);
        else if (key == "--level-trace") options.level_trace = value;
        else if (key == "--warmup-messages") options.prefix = Number(value);
        else if (key == "--throughput-replays") options.throughput_replays = Number(value);
        else if (key == "--batch-size") options.batch_size = Number(value);
        else if (key == "--ingress")
        {
            if (value == "full") options.ingress = Ingress::Full;
            else if (value == "list") options.ingress = Ingress::List;
#ifndef RUNTIME_DEOPT_RESEARCH_VARIANT_runtime
            else if (value == "local-list") options.ingress = Ingress::LocalList;
#endif
            else if (value == "table") options.ingress = Ingress::Table;
            else if (value == "bound") options.ingress = Ingress::Bound;
            else throw std::runtime_error("Invalid --ingress: " + value);
            options.ingress_name = value;
        }
        else if (key == "--cpu")
        {
            const auto cpu = Number(value);
            if (cpu > static_cast<size_t>(std::numeric_limits<int>::max())) throw std::runtime_error("CPU out of range");
            options.cpu = static_cast<int>(cpu);
        }
        else throw std::runtime_error("Unknown option: " + key);
    }
    if (options.input.empty() || (options.repeat == 0)) throw std::runtime_error("--input and a positive --repeat are required");
    if (options.throughput_replays == 0) throw std::runtime_error("--throughput-replays must be positive");
    if (options.batch_size == 1) throw std::runtime_error("--batch-size must be zero (disabled) or at least two");
    return options;
}

int Main(int argc, char** argv)
{
    const auto options = Parse(argc, argv);
    PinCpu(options.cpu);
#if defined(RUNTIME_DEOPT_RESEARCH_VARIANT_static) || defined(RUNTIME_DEOPT_RESEARCH_VARIANT_direct)
    const Config config = build::config;
#ifdef RUNTIME_DEOPT_RESEARCH_VARIANT_direct
    constexpr const char* variant = "direct";
#else
    constexpr const char* variant = "static";
#endif
    if (!options.config.empty() && !(LoadConfig(options.config) == config))
        throw std::runtime_error("Runtime config does not match the compiled static config; rebuild first");
#else
    if (options.config.empty()) throw std::runtime_error("Runtime variant requires --config");
    const Config config = LoadConfig(options.config);
    constexpr const char* variant = "runtime";
#endif
    auto input = LoadInput(options.input);
    const size_t total_frames = input.frames.size();
    const size_t end = options.end_message.value_or(total_frames);
    if (end > total_frames || options.prefix >= end) throw std::runtime_error("Invalid measured window [prefix, end)");
    input.frames.resize(end); // Retain the validated source metadata and absolute frame indices.
    const size_t measured = input.frames.size() - options.prefix;
    if (options.throughput_replays > std::numeric_limits<size_t>::max() / measured)
        throw std::runtime_error("Throughput message count overflow");
    const std::filesystem::path directory(options.output);
    if (std::filesystem::exists(directory) && !std::filesystem::is_empty(directory))
        throw std::runtime_error("Output directory is not empty; choose a fresh directory");
    std::filesystem::create_directories(directory);
    size_t measured_decoded = measured;
    if (options.ingress != Ingress::Full)
    {
        measured_decoded = 0;
        for (size_t i = options.prefix; i < input.frames.size(); ++i)
            measured_decoded += Subscribed(config.streams, input.bytes[input.frames[i].offset]);
    }
    const size_t crosses = (config.streams != Streams::Book && input.types.count('Q')) ? input.types.at('Q') : 0;
    const size_t book_ops = config.streams == Streams::Crosses ? 0 : input.book_operations;
    if (book_ops > (std::numeric_limits<size_t>::max() - crosses) / 8) throw std::runtime_error("Input too large");
    // Every mode checks against full decoding, including frames the filter would skip.
    const auto reference = Replay(input, config, book_ops * 8 + crosses, 0, 0, Ingress::Full);
    const auto event_bytes = Encode(EventWords(reference.events));
    const auto state_bytes = Encode(reference.state);
    if (options.verify_only && options.ingress != Ingress::Full)
        CheckEqual(reference, Replay(input, config, reference.events.size(), 0, 0, options.ingress));
    WriteBytes((directory / "events.bin").string(), event_bytes);
    WriteBytes((directory / "state.bin").string(), state_bytes);

    std::ostringstream identity;
    identity << "level-trace-v1 " << Hex(input.hash) << ' ' << options.prefix << ' ' << end << ' '
             << static_cast<int>(config.streams) << ' ' << static_cast<int>(config.consumer) << ' '
             << config.publish_executions << ' ' << Hex(HashBytes(event_bytes.data(), event_bytes.size()))
             << ' ' << Hex(HashBytes(state_bytes.data(), state_bytes.size()));
#ifdef RUNTIME_DEOPT_RESEARCH_VARIANT_runtime
    if (options.diagnose) Diagnose(input, config, reference, options.prefix, (directory / "levels.trace").string(), identity.str());
#endif
    std::vector<FrameActivity> activity;
    if (!options.level_trace.empty())
    {
        activity = ReadLevelTrace(options.level_trace, identity.str(), options.prefix, end);
        for (const auto& event : reference.events)
            if (event.message >= options.prefix) ++activity[event.message - options.prefix].publications;
    }
    std::map<char, size_t> window_types;
    for (size_t i = options.prefix; i < end; ++i) ++window_types[input.bytes[input.frames[i].offset]];
    std::vector<uint64_t> calibration(10000);
    for (auto& value : calibration) { const auto begin = Now(); value = Now() - begin; }
    std::ostringstream report;
    report << "{\n\"schema\":1,\"variant\":" << Quote(variant)
           << ",\"ingress\":" << Quote(options.ingress_name)
           << ",\"config\":{\"streams\":" << Quote(config.streams == Streams::Book ? "book" :
                (config.streams == Streams::Crosses ? "crosses" : "book_and_crosses"))
           << ",\"consumer\":" << Quote(config.consumer == Consumer::Bbo ? "bbo" : "levels")
           << ",\"publish_executions\":" << (config.publish_executions ? "true" : "false") << "},\n"
           << "\"build\":{\"compiler\":" << Quote(build::compiler) << ",\"type\":" << Quote(build::type)
           << ",\"flags\":" << Quote(build::flags) << ",\"lto\":" << Quote(build::lto)
           << ",\"revision\":" << Quote(build::revision) << "},\n"
           << "\"input\":{\"path\":" << Quote(std::filesystem::absolute(options.input).string())
           << ",\"bytes\":" << input.bytes.size() << ",\"fnv1a64\":" << Quote(Hex(input.hash))
           << ",\"messages\":" << total_frames << ",\"book_operations\":" << input.book_operations << ",\"types\":{";
    bool first = true;
    for (const auto& [type, count] : input.types)
    {
        if (!first) report << ',';
        first = false;
        report << Quote(std::string(1, type)) << ':' << count;
    }
    report << "}},\n\"window\":{\"first\":" << options.prefix << ",\"end_exclusive\":" << end << ",\"types\":{";
    first = true;
    for (const auto& [type, count] : window_types)
    {
        if (!first) report << ',';
        first = false;
        report << Quote(std::string(1, type)) << ':' << count;
    }
    report << '}';
    if (!activity.empty())
    {
        uint64_t calls = 0, top = 0, publications = 0;
        size_t reached = 0, touched_top = 0, published = 0;
        for (const auto& frame : activity)
        {
            calls += frame.level_calls;
            top += frame.top_calls;
            publications += frame.publications;
            reached += frame.level_calls != 0;
            touched_top += frame.top_calls != 0;
            published += frame.publications != 0;
        }
        report << ",\"level_calls\":" << calls << ",\"level_frames\":" << reached << ",\"top_calls\":" << top
               << ",\"top_frames\":" << touched_top << ",\"publications\":" << publications
               << ",\"publishing_frames\":" << published;
    }
    report << "},\n\"boundary\":\"preframed bytes in memory -> synchronous callbacks and output buffer writes complete\","
           << "\n\"state_policy\":\"fresh market per replay; prefix reconstructed before timing\","
           << "\n\"clock\":\"std::chrono::steady_clock, nanoseconds, compiler fences\","
           << "\n\"clock_period_num\":" << Clock::period::num << ",\"clock_period_den\":" << Clock::period::den
           << ",\"clock_pair_overhead\":" << Stats(calibration)
           << ",\"warmup_replays\":" << options.warmup << ",\"warmup_messages\":" << options.prefix
           << ",\"cpu_affinity\":" << options.cpu << ",\"verification\":{\"events\":" << reference.events.size()
           << ",\"events_fnv1a64\":" << Quote(Hex(HashBytes(event_bytes.data(), event_bytes.size())))
           << ",\"state_fnv1a64\":" << Quote(Hex(HashBytes(state_bytes.data(), state_bytes.size()))) << "},\n\"runs\":[";
    if (!options.verify_only)
    {
        for (size_t i = 0; i < options.warmup; ++i)
            CheckEqual(reference, Replay(input, config, reference.events.size(), 0, 0, options.ingress));
        for (size_t i = 0; i < options.repeat; ++i)
        {
            // Each timing boundary gets its own checked replay.
            const auto latency = Replay(input, config, reference.events.size(), 1, options.prefix, options.ingress);
            CheckEqual(reference, latency);
            std::string batch_stats = "null";
            std::vector<uint64_t> burst_times;
            if (options.batch_size)
            {
                auto batches = Replay(input, config, reference.events.size(), options.batch_size, options.prefix, options.ingress);
                CheckEqual(reference, batches);
                const size_t tail = measured % options.batch_size;
                const auto tail_ns = tail ? batches.samples.back() : 0;
                if (tail) batches.samples.pop_back();
                std::ofstream csv(directory / ("batches-" + std::to_string(i) + ".csv"));
                csv << "first_message,messages,elapsed_ns";
                if (!activity.empty()) csv << ",level_calls,top_calls,publications";
                csv << '\n';
                size_t first_message = options.prefix;
                const auto write_batch = [&](size_t length, uint64_t elapsed)
                {
                    csv << first_message << ',' << length << ',' << elapsed;
                    if (!activity.empty())
                    {
                        uint64_t calls = 0, top = 0, publications = 0;
                        for (size_t j = 0; j < length; ++j)
                        {
                            const auto& frame = activity[first_message - options.prefix + j];
                            calls += frame.level_calls;
                            top += frame.top_calls;
                            publications += frame.publications;
                        }
                        csv << ',' << calls << ',' << top << ',' << publications;
                    }
                    csv << '\n';
                    first_message += length;
                };
                for (auto elapsed : batches.samples) write_batch(options.batch_size, elapsed);
                if (tail) write_batch(tail, tail_ns);
                csv.close();
                if (!csv) throw std::runtime_error("Cannot write batch timings");
                batch_stats = Stats(batches.samples);
                auto publications = Replay(input, config, reference.events.size(), options.batch_size,
                                           options.prefix, options.ingress, true);
                CheckEqual(reference, publications);
                burst_times = std::move(publications.samples);
            }
            uint64_t throughput_ns = 0;
            for (size_t pass = 0; pass < options.throughput_replays; ++pass)
            {
                const auto throughput = Replay(input, config, reference.events.size(), 0, options.prefix, options.ingress);
                CheckEqual(reference, throughput);
                throughput_ns += throughput.elapsed_ns;
            }
            const auto distributions = Distributions(input, latency, options.prefix, directory / ("histogram-" + std::to_string(i) + ".csv"),
                                                     std::move(burst_times), options.batch_size != 0, activity);
            if (i != 0) report << ',';
            const size_t throughput_messages = measured * options.throughput_replays;
            report << "\n{\"index\":" << i << ",\"messages\":" << measured
                   << ",\"decoded_messages\":" << measured_decoded
                   << ",\"batch_size\":" << options.batch_size << ",\"full_batch_elapsed_ns\":" << batch_stats
                   << ",\"latency_pass_elapsed_ns\":" << latency.elapsed_ns
                   << ",\"throughput_pass_elapsed_ns\":" << throughput_ns
                   << ",\"throughput_replays\":" << options.throughput_replays
                   << ",\"throughput_messages\":" << throughput_messages
                   << ",\"throughput_msg_s\":";
            if (throughput_ns) report << (static_cast<double>(throughput_messages) * 1e9 / static_cast<double>(throughput_ns));
            else report << "null";
            report << ",\"distributions\":" << distributions << '}';
            std::cout << variant << " run " << i << ": " << distributions << '\n';
        }
    }
    report << "\n]}\n";
    std::ofstream output(directory / "report.json");
    output << report.str();
    output.close();
    if (!output) throw std::runtime_error("Cannot write report");
    std::cout << variant << ": " << input.frames.size() << " messages, " << reference.events.size()
              << " events; report: " << (directory / "report.json") << '\n';
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    try { return Main(argc, argv); }
    catch (const std::exception& error) { std::cerr << "specialization: " << error.what() << '\n'; return 1; }
}
