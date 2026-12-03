#pragma once

#include "consumer.h"

#include <array>

namespace RuntimeDeoptResearchScenarios {

using Accessor = uint64_t (*)(const Update&);
inline constexpr std::array<Accessor, 6> fields{Price::Value, [](const Update& u) { return u.shares; }, Notional::Value,
    [](const Update& u) { return u.timestamp; }, [](const Update& u) -> uint64_t { return u.price / 100; },
    [](const Update& u) { return u.shares / 100; }};

inline uint64_t ReadField(uint64_t id, const Update& u)
{
    switch (id)
    {
        case 0: return fields[0](u);
        case 1: return fields[1](u);
        case 2: return fields[2](u);
        case 3: return fields[3](u);
        case 4: return fields[4](u);
        case 5: return fields[5](u);
        default: throw std::runtime_error("Invalid field id");
    }
}

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Schema)
void Process(const Update& u, const auto& plan, Output& out)
{
    const uint64_t arg = mode == Mode::Static ? fixed : plan.settings.value;
    if constexpr (mode == Mode::Prepared)
        out.Publish(u, 0, plan.value_field(u), plan.quantity_field(u));
    else
        out.Publish(u, 0, ReadField(arg & 7, u), ReadField(arg >> 3, u));
}
} // namespace RuntimeDeoptResearchScenarios
