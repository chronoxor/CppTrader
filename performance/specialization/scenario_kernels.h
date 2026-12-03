#pragma once

#include "scenarios/changes.h"
#include "scenarios/consumer.h"
#include "scenarios/conversion.h"
#include "scenarios/filters.h"
#include "scenarios/routing.h"
#include "scenarios/schema.h"

namespace RuntimeDeoptResearchScenarios {

struct Profile
{
    std::string_view name;
    Operation operation;
    Stream stream;
    uint64_t argument;
};

inline constexpr Profile profiles[] = {
    {"add-raw",           Operation::Raw,       Stream::Adds,        0},
    {"watch-one",         Operation::Watch,     Stream::Adds,        1},
    {"watch-eight",       Operation::Watch,     Stream::Adds,        8},
    {"price-native",      Operation::Price,     Stream::Adds,        1},
    {"price-cents",       Operation::Price,     Stream::Adds,      100},
    {"cross-round-lots",  Operation::Lots,      Stream::Crosses,   100},
    {"auction-ms",        Operation::Bucket,    Stream::Imbalances, 1000000},
    {"shard-eight",       Operation::Shard,     Stream::Imbalances,  8},
    {"shard-seven",       Operation::Shard,     Stream::Imbalances,  7},
    {"opening-only",      Operation::CrossType, Stream::Imbalances, 'O'},
    {"closing-only",      Operation::CrossType, Stream::Imbalances, 'C'},
    {"change-price",      Operation::Changes,   Stream::Imbalances,  1},
    {"change-price-size", Operation::Changes,   Stream::Imbalances,  3},
    {"consumer-price",    Operation::Consumer,  Stream::Adds,        0},
    {"consumer-notional", Operation::Consumer,  Stream::Adds,        1},
    {"fanout-one",        Operation::Fanout,    Stream::Adds,        1},
    {"fanout-three",      Operation::Fanout,    Stream::Adds,        7},
    {"auction-watch-one",  Operation::Watch,       Stream::Imbalances,    1},
    {"auction-watch-eight",Operation::Watch,       Stream::Imbalances,    8},
    {"mpid-one",           Operation::Participant, Stream::Participants,  1},
    {"mpid-eight",         Operation::Participant, Stream::Participants,  8},
    {"schema-price-size",  Operation::Schema,      Stream::Adds,          8},
    {"schema-notional-lots", Operation::Schema,    Stream::Adds,         42},
    {"cross-five-min",    Operation::CrossBar,  Stream::Crosses,     300000000000ULL},
};

struct Settings
{
    uint64_t value{};
    std::array<uint16_t, watchlist.size()> symbols{};
    std::array<uint32_t, participants.size()> mpids{};
};

struct Plan
{
    Plan(const Settings& config, Operation op) : settings(config), divider(std::max<uint64_t>(1, config.value)),
        metric(config.value == 0 ? static_cast<const Metric&>(price) : static_cast<const Metric&>(notional)),
        read(config.value == 0 ? Price::Value : Notional::Value)
    {
        if (op == Operation::Watch)
        {
            lookup.resize(65536);
            for (size_t i = 0; i < settings.value; ++i) lookup[settings.symbols[i]] = 1;
        }
        if (op == Operation::Shard)
        {
            lookup.resize(65536);
            for (size_t i = 0; i < lookup.size(); ++i) lookup[i] = static_cast<uint16_t>(i % settings.value);
        }
        if (op == Operation::Participant)
        {
            sorted_mpids = settings.mpids;
            std::sort(sorted_mpids.begin(), sorted_mpids.begin() + settings.value);
        }
        if (op == Operation::Schema)
        {
            value_field = fields.at(settings.value & 7);
            quantity_field = fields.at(settings.value >> 3);
        }
        if (op == Operation::Fanout)
            for (unsigned i = 0; i < routes.size(); ++i)
                if ((settings.value >> i) & 1) routes[route_count++] = i;
    }

    Settings settings;
    Divider divider;
    Price price;
    Notional notional;
    const Metric& metric;
    uint64_t (*read)(const Update&);
    std::vector<uint16_t> lookup;
    std::array<uint32_t, participants.size()> sorted_mpids{};
    Accessor value_field{}, quantity_field{};
    std::array<unsigned, 3> routes{};
    size_t route_count = 0;
};

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Raw)
void Process(const Update& u, const Plan&, Output& out)
{
    out.Publish(u, 0, u.price, u.shares);
}
} // namespace RuntimeDeoptResearchScenarios
