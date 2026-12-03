#pragma once

#include "common.h"

namespace RuntimeDeoptResearchScenarios {

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Changes)
void Process(const Update& u, const auto& plan, Output& out)
{
    const uint64_t arg = mode == Mode::Static ? fixed : plan.settings.value;
    auto& last = out.quotes[u.symbol];
    // The size field belongs to the subscription only when bit 1 is enabled.
    const uint64_t quantity = (arg & 2) ? u.shares : 0;
    if (!last.valid || last.price != u.price || last.quantity != quantity)
    {
        last = {u.price, quantity, true};
        out.Publish(u, 0, u.price, quantity);
    }
}
} // namespace RuntimeDeoptResearchScenarios
