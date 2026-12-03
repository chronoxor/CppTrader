#pragma once

#include "consumer.h"

namespace RuntimeDeoptResearchScenarios {

inline void Deliver(const Update& u, unsigned route, Output& out)
{
    switch (route)
    {
        case 0: out.Publish(u, route, u.price, u.shares); break;
        case 1: out.Publish(u, route, Notional::Value(u), u.shares); break;
        case 2: out.Publish(u, route, u.timestamp, u.price); break;
    }
}

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Shard)
void Process(const Update& u, const auto& plan, Output& out)
{
    const uint64_t arg = mode == Mode::Static ? fixed : plan.settings.value;
    const uint64_t shard = mode == Mode::Prepared ? plan.lookup[u.symbol] : u.symbol % arg;
    out.Publish(u, shard, u.price, u.shares);
}

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Fanout)
void Process(const Update& u, const auto& plan, Output& out)
{
    const uint64_t arg = mode == Mode::Static ? fixed : plan.settings.value;
    if constexpr (mode == Mode::Prepared)
    {
        for (size_t i = 0; i < plan.route_count; ++i) Deliver(u, plan.routes[i], out);
    }
    else
    {
        for (unsigned route = 0; route < 3; ++route)
            if ((arg >> route) & 1) Deliver(u, route, out);
    }
}
} // namespace RuntimeDeoptResearchScenarios
