// The game's own trophies. The Switch version still counts and decides them, in one function (trophy_event), and hands the
// number of each to another that was left empty (trophy_award): the runtime listens there. Numbers and Steam's achievements
// match one to one (achievements.txt). Offsets are those of main 1.0.0, build 663052C2C7E8C357, and are used on no other.
#pragma once
#include <cstdint>
#include <initializer_list>

namespace p3p_trophies {

constexpr uint64_t kTextSize = 0x38d0a0;
constexpr uint64_t kEvent = 0x229f70;       // (event, value, count)
constexpr uint64_t kAward = 0x26c700;       // (trophy)
constexpr uint64_t kSavePointer = 0x70e800;  // -> the state that goes into a save
constexpr uint64_t kCounters = 0x4fe8;

struct Word {
    uint64_t at;
    uint32_t value;
};
// Enough of the code to know that it is that one.
constexpr Word kExpected[] = {{0x229f60, 0x52800022}, {0x229f64, 0x14000003}, {0x229f70, 0xa9bd7bfd}, {0x229f74, 0xa90157f6},
                              {0x26c6f0, 0x14000004}, {0x26c700, 0x2a1f03e0}, {0x26c704, 0xd65f03c0},
                              {0x1e3be0, 0xf0002948}, {0x1e3be4, 0xf9440108}, {0x1e3be8, 0x5289fd09}};

// What the save that is loaded reached already, a bit for each trophy, by the game's own counters and thresholds.
// c: at kCounters. Only what they tell: the game keeps no count of the bosses, for one.
inline uint64_t reached(const uint32_t* c) {
    const uint32_t fusions = c[0xc8 / 4], links = c[0xcc / 4], leads = c[0xd0 / 4];
    const uint32_t all_out = c[0xd4 / 4], weaknesses = c[0xd8 / 4], bought = c[0xdc / 4];
    for (uint32_t n : {fusions, links, leads, all_out, weaknesses, bought})
        if (n > 1000000) return 0;  // not counters: nothing is loaded there
    uint64_t out = 0;
    auto met = [&out](int trophy, bool yes) { out |= uint64_t(yes) << trophy; };
    met(10, fusions >= 50);
    met(18, links >= 1);
    met(19, links >= 22);
    met(20, (leads & 0x11) == 0x11);
    met(23, bought >= 5);
    met(25, links >= 10);
    met(30, all_out >= 50);
    met(31, weaknesses >= 100);
    return out;
}

// What the state shows at one look counts when the next look shows it too: a save may be half loaded at the first.
struct Looks {
    uint64_t last = 0;

    uint64_t look(uint64_t now) {
        const uint64_t both = now & last;
        last = now;
        return both;
    }
};

}  // namespace p3p_trophies
