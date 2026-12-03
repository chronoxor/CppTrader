#pragma once

#include "common.h"

#include <bit>
#include <limits>

namespace RuntimeDeoptResearchScenarios {

// Exact unsigned division by an invariant. floor((2^64-1)/d) gives an estimate
// at most one below floor(x/d); the residual comparison supplies that last unit.
class Divider
{
public:
    explicit Divider(uint64_t d) : _d(d), _power_of_two(std::has_single_bit(d)), _shift(std::countr_zero(d)),
                                    _multiplier(std::numeric_limits<uint64_t>::max() / d) {}
    uint64_t Quotient(uint64_t x) const
    {
        if (_power_of_two) return x >> _shift;
#ifdef __SIZEOF_INT128__
        const auto q = static_cast<uint64_t>((static_cast<__uint128_t>(x) * _multiplier) >> 64);
        return q + (x - q * _d >= _d);
#else
        return x / _d;
#endif
    }
private:
    uint64_t _d;
    bool _power_of_two;
    int _shift;
    [[maybe_unused]] uint64_t _multiplier;
};

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (op == Operation::Price || op == Operation::Lots || op == Operation::Bucket || op == Operation::CrossBar)
void Process(const Update& u, const auto& plan, Output& out)
{
    const uint64_t arg = mode == Mode::Static ? fixed : plan.settings.value;
    uint64_t x = u.timestamp;
    if constexpr (op == Operation::Price) x = u.price;
    if constexpr (op == Operation::Lots) x = u.shares;
    const uint64_t value = mode == Mode::Prepared ? plan.divider.Quotient(x) : x / arg;
    if constexpr (op == Operation::CrossBar) out.Publish(u, 0, value, u.shares / 100);
    else out.Publish(u, 0, value, op == Operation::Lots ? u.price : u.shares);
}
} // namespace RuntimeDeoptResearchScenarios
