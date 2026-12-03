#pragma once

#include "common.h"

#include <array>
#include <string_view>

namespace RuntimeDeoptResearchScenarios {

// Session-specific StockLocate values in the bundled recording.
inline constexpr std::array<uint16_t, 8> watchlist{15, 5022, 377, 5414, 7486, 3259, 3953, 6982};

inline constexpr std::array<std::string_view, 8> participants{"NITE", "CDRG", "ATDF", "SOHO", "UBSS", "ETMM", "CANT", "BOOK"};

constexpr uint32_t ParticipantId(std::string_view name)
{
    uint32_t id = 0;
    for (unsigned char c : name) id = (id << 8) | c;
    return id;
}

inline constexpr auto participant_ids = [] {
    std::array<uint32_t, participants.size()> ids{};
    for (size_t i = 0; i < ids.size(); ++i) ids[i] = ParticipantId(participants[i]);
    return ids;
}();

constexpr bool CanFilterBeforeDecode(Operation op)
{
    return op == Operation::Watch || op == Operation::CrossType || op == Operation::Participant;
}

template<Operation op, Mode mode, uint64_t fixed>
bool Accept(uint32_t key, const auto& plan)
{
    static_assert(CanFilterBeforeDecode(op));
    const uint64_t arg = mode == Mode::Static ? fixed : plan.settings.value;
    if constexpr (op == Operation::CrossType) return key == arg;
    else if constexpr (op == Operation::Watch)
    {
        if constexpr (mode == Mode::Prepared) return plan.lookup[key] != 0;
        const auto& symbols = mode == Mode::Static ? watchlist : plan.settings.symbols;
        const auto end = symbols.begin() + arg;
        return std::find(symbols.begin(), end, key) != end;
    }
    else
    {
        if constexpr (mode == Mode::Prepared)
            return std::binary_search(plan.sorted_mpids.begin(), plan.sorted_mpids.begin() + arg, key);
        const auto& ids = mode == Mode::Static ? participant_ids : plan.settings.mpids;
        const auto end = ids.begin() + arg;
        return std::find(ids.begin(), end, key) != end;
    }
}

template<Operation op>
void PublishAccepted(const Update& u, Output& out)
{
    if constexpr (op == Operation::Participant) out.Publish(u, 0, u.participant, static_cast<uint8_t>(u.qualifier));
    else out.Publish(u, 0, u.price, u.shares);
}

template<Operation op, Mode mode, uint64_t fixed = 0>
    requires (CanFilterBeforeDecode(op))
void Process(const Update& u, const auto& plan, Output& out)
{
    uint32_t key = u.symbol;
    if constexpr (op == Operation::Participant) key = u.participant;
    if constexpr (op == Operation::CrossType) key = static_cast<uint8_t>(u.qualifier);
    if (Accept<op, mode, fixed>(key, plan)) PublishAccepted<op>(u, out);
}
} // namespace RuntimeDeoptResearchScenarios
