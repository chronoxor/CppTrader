#pragma once

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace RuntimeDeoptResearchScenarios {

enum class Stream { Adds, Crosses, Imbalances, Participants };
enum class Operation { Raw, Watch, Price, Lots, Bucket, Shard, CrossType, Changes, Consumer, Fanout, CrossBar, Participant, Schema };
enum class Mode { Runtime, Prepared, Static };

struct Update
{
    uint64_t message, timestamp, shares;
    uint32_t price;
    uint16_t symbol;
    char qualifier;
    uint32_t participant{};
};

struct Publication
{
    uint64_t message, symbol, destination, value, quantity;
    bool operator==(const Publication&) const = default;
};

struct LastQuote
{
    uint64_t price{}, quantity{};
    bool valid{};
    bool operator==(const LastQuote&) const = default;
};

struct Output
{
    explicit Output(size_t capacity, bool track_quotes) : events(capacity), quotes(track_quotes ? 65536 : 0) {}
    std::vector<Publication> events;
    std::vector<LastQuote> quotes;
    size_t count = 0;

    void Reset()
    {
        count = 0;
        std::fill(quotes.begin(), quotes.end(), LastQuote{});
    }

    void Publish(const Update& u, uint64_t destination, uint64_t value, uint64_t quantity)
    {
        if (count == events.size()) throw std::runtime_error("Publication capacity exceeded");
        events[count++] = {u.message, u.symbol, destination, value, quantity};
    }
};
} // namespace RuntimeDeoptResearchScenarios
