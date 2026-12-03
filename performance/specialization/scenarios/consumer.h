#pragma once

#include "common.h"

namespace RuntimeDeoptResearchScenarios {

struct Metric
{
    virtual ~Metric() = default;
    virtual uint64_t Read(const Update&) const = 0;
};
struct Price final : Metric
{
    static uint64_t Value(const Update& u) { return u.price; }
    uint64_t Read(const Update& u) const override { return Value(u); }
};
struct Notional final : Metric
{
    static uint64_t Value(const Update& u) { return static_cast<uint64_t>(u.price) * u.shares; }
    uint64_t Read(const Update& u) const override { return Value(u); }
};

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Consumer)
void Process(const Update& u, const auto& plan, Output& out)
{
    const uint64_t arg = mode == Mode::Static ? fixed : plan.settings.value;
    uint64_t value;
    if constexpr (mode == Mode::Runtime) value = plan.metric.Read(u);
    else if constexpr (mode == Mode::Prepared) value = plan.read(u);
    else if constexpr (fixed == 0) value = plan.price.Read(u);
    else value = plan.notional.Read(u);
    out.Publish(u, arg, value, u.shares);
}
} // namespace RuntimeDeoptResearchScenarios
