// What a save had already reached (games/p3p/trophies.h).
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

#include "callers.h"
#include "trophies.h"

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static uint64_t bits(std::initializer_list<int> trophies) {
    uint64_t out = 0;
    for (int t : trophies) out |= 1ull << t;
    return out;
}

int main() {
    using namespace p3p_trophies;
    uint32_t c[0x100 / 4] = {};
    uint32_t &fusions = c[0xc8 / 4], &links = c[0xcc / 4], &leads = c[0xd0 / 4];
    uint32_t &all_out = c[0xd4 / 4], &weaknesses = c[0xd8 / 4], &bought = c[0xdc / 4];
    CHECK(reached(c) == 0);  // a new game
    fusions = 49, leads = 1, all_out = 49, weaknesses = 99, bought = 4;
    CHECK(reached(c) == 0);
    leads = 0x10;
    CHECK(reached(c) == 0);
    links = 9;
    CHECK(reached(c) == bits({18}));
    fusions = 50, links = 10, leads = 0x11, all_out = 50, weaknesses = 100, bought = 5;
    CHECK(reached(c) == bits({10, 18, 20, 23, 25, 30, 31}));
    links = 22;
    CHECK(reached(c) == bits({10, 18, 19, 20, 23, 25, 30, 31}));
    all_out = 0xcdcdcdcd;  // not a save
    CHECK(reached(c) == 0);

    Looks l;
    CHECK(l.look(6) == 0 && l.look(2) == 2 && l.look(4) == 0 && l.look(4) == 4);
    // stp x29, x30, [sp, #-48]! / nop / bl +8 / ret / b -8 / nop
    const uint32_t code[] = {0xa9bd7bfd, 0xd503201f, 0x94000002, 0xd65f03c0, 0x17fffffe, 0xd503201f};
    using namespace p3p_callers;
    CHECK(branch(code[2], 8) == 16 && branch(code[4], 16) == 8 && branch(code[0], 0) == -1);
    CHECK((sites(code, sizeof code, {8, 16}) == std::vector<uint64_t>{8, 16}));
    CHECK(prologue(code[0]) && prologue(0xd10083ff) && prologue(0xf81e0ff3) && !prologue(code[1]) && !prologue(0xa90157f6));
    CHECK(!prologue(0x910083ff) && !prologue(0xa8c37bfd));  // the epilogues
    // adrp x0, 0x4c7000 / add x0, x0, #0x40a, as at main+229fc0
    std::vector<uint32_t> far(0x229fc0 / 4 + 4, 0xd503201f);
    far[0x229fc0 / 4] = 0xd00014e0, far[0x229fc4 / 4] = 0x91102800;
    CHECK((references(far.data(), far.size() * 4, {0x4c740a}).size() == 1));
    std::puts("trophy checks passed");
}
