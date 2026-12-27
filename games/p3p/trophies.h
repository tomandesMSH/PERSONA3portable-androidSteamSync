// The game's own trophies. The Switch version still counts and decides them, in one function (trophy_event), and hands the
// number of each to another that was left empty (trophy_award): the runtime listens there. Numbers and Steam's achievements
// match one to one (achievements.txt). Offsets are those of main 1.0.0, build 663052C2C7E8C357, and are used on no other.
#pragma once
#include <cstdint>

namespace p3p_trophies {

constexpr uint64_t kTextSize = 0x38d0a0;
constexpr uint64_t kEvent = 0x229f70;       // (event, value, count)
constexpr uint64_t kAward = 0x26c700;       // (trophy)
constexpr uint64_t kSavePointer = 0x70e800;  // -> the state that goes into a save
constexpr uint64_t kCounters = 0x4fe8;
constexpr uint64_t kStatsAlreadyMaxed = 0x22441c;  // the return address of the "already at the maximum" report

struct Word {
    uint64_t at;
    uint32_t value;
};
// Enough of the code to know that it is that one.
constexpr Word kExpected[] = {{0x229f60, 0x52800022}, {0x229f64, 0x14000003}, {0x229f70, 0xa9bd7bfd}, {0x229f74, 0xa90157f6},
                              {0x26c6f0, 0x14000004}, {0x26c700, 0x2a1f03e0}, {0x26c704, 0xd65f03c0},
                              {0x1e3be0, 0xf0002948}, {0x1e3be4, 0xf9440108}, {0x1e3be8, 0x5289fd09}};

}  // namespace p3p_trophies
