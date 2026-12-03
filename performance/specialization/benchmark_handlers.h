#pragma once

#include "trader/matching/market_handler.h"

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace RuntimeDeoptResearchBenchmark {
using CppTrader::Matching::Level;
using CppTrader::Matching::MarketHandler;
using CppTrader::Matching::Order;
using CppTrader::Matching::OrderBook;

// Fixed-width records; serialized as ten little-endian uint64 words, never raw structs.
// kind: 1=BBO, 2=level add, 3=level update, 4=level delete, 5=execution.
struct Event
{
    uint64_t message, kind, symbol, side, price, quantity, orders, ask_price, ask_quantity, order_id;
    bool operator==(const Event&) const = default;
};

class Sink
{
public:
    explicit Sink(size_t capacity) : events(capacity) {}
    void Emit(Event event)
    {
        if (count == events.size()) throw std::runtime_error("Output capacity exceeded");
        event.message = message;
        events[count++] = event;
    }
    std::vector<Event> events;
    size_t count = 0;
    size_t message = 0;
};

class OutputHandler : public MarketHandler
{
public:
    OutputHandler(Sink& sink, bool publish) : _sink(sink), _publish(publish) {}
protected:
    Sink& _sink;
    bool _publish;
    void onExecuteOrder(const Order& order, uint64_t price, uint64_t quantity) override
    {
        if (_publish)
            _sink.Emit({0, 5, order.SymbolId, static_cast<uint64_t>(order.Side), price, quantity, 0, 0, 0, order.Id});
    }
};

class BboHandler final : public OutputHandler
{
public:
    using OutputHandler::OutputHandler;
    using MarketHandler::onAddLevel;
    using MarketHandler::onUpdateLevel;
    using MarketHandler::onDeleteLevel;

    void onUpdateOrderBook(const OrderBook& book, bool top) override
    {
        if (!top) return;
        const auto* bid = book.best_bid();
        const auto* ask = book.best_ask();
        // side carries presence bits (bid=1, ask=2), distinguishing an absent side.
        _sink.Emit({0, 1, book.symbol().Id, static_cast<uint64_t>((bid ? 1 : 0) | (ask ? 2 : 0)),
            bid ? bid->Price : 0, bid ? bid->TotalVolume : 0, 0,
            ask ? ask->Price : 0, ask ? ask->TotalVolume : 0, 0});
    }
};

class LevelHandler final : public OutputHandler
{
public:
    using OutputHandler::OutputHandler;
    using MarketHandler::onUpdateOrderBook;

protected:
    void EmitLevel(const OrderBook& book, const Level& level, uint64_t kind)
    {
        _sink.Emit({0, kind, book.symbol().Id, static_cast<uint64_t>(level.Type), level.Price,
            level.TotalVolume, level.Orders, 0, 0, 0});
    }
public:
    void onAddLevel(const OrderBook& book, const Level& level, bool) override { EmitLevel(book, level, 2); }
    void onUpdateLevel(const OrderBook& book, const Level& level, bool) override { EmitLevel(book, level, 3); }
    void onDeleteLevel(const OrderBook& book, const Level& level, bool) override { EmitLevel(book, level, 4); }
};

#ifdef RUNTIME_DEOPT_RESEARCH_DIRECT_LEVEL_HANDLER
using DirectLevelHandler = RUNTIME_DEOPT_RESEARCH_DIRECT_LEVEL_HANDLER;
#endif
} // namespace RuntimeDeoptResearchBenchmark
