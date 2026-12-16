#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <vector>

namespace nf::slots {
// The match has six remote slots on a PC with one local player. Local controller
// indices and the engine's puppet indices are different on each PC.
constexpr int kBotSlots = 6;  // each PC represents other PCs' players in these slots
constexpr int kCapacity = 1 + kBotSlots;
constexpr int BotLimit(int humans) {
    return std::clamp(kCapacity - humans, 0, kBotSlots);
}
constexpr uint8_t kEmpty = 0xfe;

struct Key {
    uint8_t peer = kEmpty, local = 0;
    bool operator==(const Key&) const = default;
    bool bot() const { return peer == 0 && local >= 4; }
};
using Seats = std::array<Key, kCapacity>;

// Ready bits use the client's local player indices, not network seat numbers.
struct Readiness {
    int people = 0, ready = 0;
    bool all() const { return ready == people; }
    void add_client(uint32_t players, uint32_t confirmed) {
        players &= 15u;
        // Reserve one unready player while this PC is still choosing a name.
        people += players ? std::popcount(players) : 1;
        ready += std::popcount(players & confirmed);
    }
};

// Keep a person's number while connected, even across name changes or gaps.
// A new human can take a bot's place. Bots fill the remaining places last.
inline Seats Assign(const Seats& previous, const std::vector<Key>& people, const std::vector<Key>& bots) {
    Seats next{};
    for (size_t i = 0; i < next.size(); ++i) {
        const auto old = previous[i];
        if (std::find(people.begin(), people.end(), old) != people.end()) next[i] = old;
    }
    auto add = [&](Key who) {
        if (std::find(next.begin(), next.end(), who) != next.end()) return;
        auto free = std::find(next.begin(), next.end(), Key{});
        if (free != next.end()) *free = who;
    };
    for (auto player : people) add(player);
    for (auto bot : bots) add(bot);
    return next;
}

// Optional trailer on the existing lobby packet. It contains no player addresses.
// Old clients still consume the original settings, names and movement rule.
struct Snapshot {
    uint32_t magic = 0x31544c53;  // SLT1
    uint32_t sequence = 0;
    Seats seats{};
    uint8_t padding[2]{};
};
static_assert(sizeof(Snapshot) == 24);
}  // namespace nf::slots
