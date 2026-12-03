#pragma once

#include "scenarios/filters.h"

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
};

struct Settings
{
    uint64_t value{};
    std::array<uint16_t, watchlist.size()> symbols{};
    std::array<uint32_t, participants.size()> mpids{};
};

struct Plan
{
    Plan(const Settings& config, Operation op) : settings(config)
    {
        if (op == Operation::Watch)
        {
            lookup.resize(65536);
            for (size_t i = 0; i < settings.value; ++i) lookup[settings.symbols[i]] = 1;
        }
    }

    Settings settings;
    std::vector<uint16_t> lookup;
};

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Raw)
void Process(const Update& u, const Plan&, Output& out)
{
    out.Publish(u, 0, u.price, u.shares);
}
} // namespace RuntimeDeoptResearchScenarios
