// Who calls a function of the game: its direct branches, and the start of the function each one is in. For the log only.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace p3p_callers {

// Where the B or BL at offset `at` goes; -1: another instruction.
inline int64_t branch(uint32_t word, uint64_t at) {
    if ((word & 0x7C000000u) != 0x14000000u) return -1;
    int64_t imm = word & 0x3FFFFFFu;
    if (imm & 0x2000000) imm -= 0x4000000;
    return int64_t(at) + imm * 4;
}

// The instruction that makes room on the stack: normally a function's first.
inline bool prologue(uint32_t w) {
    return (w & 0xFFE003E0u) == 0xA9A003E0u     // stp x, x, [sp, #-n]!
           || (w & 0xFFE003E0u) == 0x6DA003E0u  // stp d, d, [sp, #-n]!
           || (w & 0xFFF00FE0u) == 0xF8100FE0u  // str x, [sp, #-n]!
           || (w & 0xFFC003FFu) == 0xD10003FFu; // sub sp, sp, #n
}

// The start of the function that holds offset `at`; `at` itself when none is near.
inline uint64_t start(const uint32_t* text, uint64_t at) {
    for (uint64_t k = at / 4 + 1; k-- > 0 && at / 4 - k < 2000;)
        if (prologue(text[k])) return k * 4;
    return at;
}

// The offsets of the branches to any of `targets`.
inline std::vector<uint64_t> sites(const uint32_t* text, uint64_t size, const std::vector<uint64_t>& targets) {
    std::vector<uint64_t> out;
    for (uint64_t at = 0; at + 4 <= size; at += 4) {
        const int64_t to = branch(text[at / 4], at);
        if (to < 0) continue;
        for (uint64_t t : targets)
            if (uint64_t(to) == t) {
                out.push_back(at);
                break;
            }
    }
    return out;
}

// Which of `targets` the code makes the address of (adrp, then add or a load from it, close by), and where.
inline std::vector<std::pair<uint64_t, uint64_t>> references(const uint32_t* text, uint64_t size, const std::vector<uint64_t>& targets) {
    std::vector<uint64_t> sorted = targets;
    std::sort(sorted.begin(), sorted.end());
    std::vector<std::pair<uint64_t, uint64_t>> out;
    for (uint64_t k = 0; k < size / 4; k++) {
        const uint32_t a = text[k];
        if ((a & 0x9F000000u) != 0x90000000u) continue;
        int64_t pages = int64_t((a >> 5 & 0x7FFFF) << 2 | (a >> 29 & 3));
        if (pages & 0x100000) pages -= 0x200000;
        const uint64_t page = (k * 4 & ~0xFFFull) + uint64_t(pages * 4096);
        for (uint64_t i = k + 1; i < size / 4 && i <= k + 12; i++) {
            const uint32_t w = text[i];
            if ((w >> 5 & 31) != (a & 31)) continue;
            uint64_t low = w >> 10 & 0xFFF;
            if ((w & 0x3B000000u) == 0x39000000u) low <<= w >> 30;  // a load or store with an offset
            else if ((w & 0xFFC00000u) != 0x91000000u) continue;    // add
            if (std::binary_search(sorted.begin(), sorted.end(), page + low)) out.push_back({page + low, i * 4});
        }
    }
    return out;
}

}  // namespace p3p_callers
