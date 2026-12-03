#pragma once

#include "scenarios/common.h"

#include <string_view>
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
};

struct Settings
{
    uint64_t value{};
};

struct Plan
{
    Plan(const Settings& config, Operation) : settings(config)
    {
    }

    Settings settings;
};

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Raw)
void Process(const Update& u, const Plan&, Output& out)
{
    out.Publish(u, 0, u.price, u.shares);
}
} // namespace RuntimeDeoptResearchScenarios
