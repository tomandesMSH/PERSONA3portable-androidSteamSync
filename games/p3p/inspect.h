// Looks inside the player's own copy of the game, for the log only: what the lines of <data folder>/inspect.txt ask, or
// kDefault without that file. Offsets are of main, in hex. Temporary: to find how battles could be reported (trophies.h).
//   words <offset> <count>   32-bit words
//   strings <text>           strings that contain it, and the code that uses each
//   callers <offset>         the branches to a function and the tables that hold it, with the code around
//   refs <offset>            the code that makes this address
//   count <offset>           hook: how often each place calls it, every second
//   trace <offset>           hook: the first 300 calls, with their arguments
//   scripts <offset>         the scripts in memory that use the command whose entry in the commands' table is there
#pragma once
#include <sys/mman.h>
#include <sys/uio.h>
#include <unistd.h>

#include <chrono>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "callers.h"

namespace nx::p3p_inspect {

using namespace p3p_callers;
using ull = unsigned long long;

constexpr const char* kDefault =
    "words 64d000 3072\n"  // the scripts' commands
    "words 211000 1792\n"  // what runs them
    "strings btl\nstrings battle\nstrings Battle\nstrings .bf\n"
    "count 211ca0\n"  // a command reads an argument
    "trace 22a210\n"  // the command that reports an event
    "scripts 64f018\n";

struct Main {
    uint64_t base = 0, text = 0, file = 0;  // the sizes of the code and of all that comes from the file
    const uint32_t* code() const { return reinterpret_cast<const uint32_t*>(base); }
} g_main;

double seconds() {
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

void words(uint64_t at, uint64_t count, const char* what = "words") {
    at &= ~3ull;
    for (uint64_t k = 0; k < count && at + 4 * k + 32 <= g_main.file; k += 8) {
        const uint32_t* w = g_main.code() + at / 4 + k;
        log("inspect: %s %llx: %08x %08x %08x %08x %08x %08x %08x %08x", what, ull(at + 4 * k), w[0], w[1], w[2], w[3], w[4],
            w[5], w[6], w[7]);
    }
}

void around(uint64_t at) { words(at > 192 ? at - 192 : 0, 64, "code"); }

void strings(const std::string& text) {
    const char* p = reinterpret_cast<const char*>(g_main.base);
    std::vector<uint64_t> found;
    for (uint64_t at = g_main.text; at + text.size() < g_main.file && found.size() < 150; at++) {
        if (std::memcmp(p + at, text.data(), text.size()) != 0) continue;
        uint64_t from = at, to = at;
        while (from > g_main.text && p[from - 1] >= 32 && p[from - 1] < 127 && at - from < 200) from--;
        while (to < g_main.file && p[to] >= 32 && p[to] < 127 && to - at < 200) to++;
        if (to < g_main.file && p[to] == 0 && to - from >= 4) found.push_back(from);
        at = to;
    }
    const auto users = references(g_main.code(), g_main.text, found);
    for (uint64_t s : found) {
        std::string line;
        int n = 0;
        for (const auto& [target, at] : users) {
            if (target != s || ++n > 12) continue;
            char b[48];
            std::snprintf(b, sizeof b, " %llx(%llx)", ull(at), ull(start(g_main.code(), at)));
            line += b;
        }
        log("inspect: string %llx \"%.200s\" used at%s", ull(s), p + s, line.c_str());
    }
}

void callers(uint64_t f) {
    int n = 0;
    for (uint64_t at : sites(g_main.code(), g_main.text, {f})) {
        if (++n > 60) break;
        log("inspect: caller of %llx: %llx in %llx", ull(f), ull(at), ull(start(g_main.code(), at)));
        around(at);
    }
    for (uint64_t at = (g_main.text + 7) & ~7ull; at + 8 <= g_main.file; at += 8)
        if (*reinterpret_cast<const uint64_t*>(g_main.base + at) == g_main.base + f) log("inspect: %llx holds %llx", ull(at), ull(f));
}

void refs(uint64_t to) {
    int n = 0;
    for (const auto& [target, at] : references(g_main.code(), g_main.text, {to})) {
        if (++n > 60) break;
        log("inspect: %llx used at %llx in %llx", ull(target), ull(at), ull(start(g_main.code(), at)));
        around(at);
    }
}

// ---- hooks ----

struct Hook {
    uint64_t at = 0, original = 0;
    bool each = false;
    int shown = 0;
    std::map<uint64_t, uint32_t> calls;  // since the last report, by who called
};
constexpr int kHooks = 24;
Hook g_hooks[kHooks];
int g_hook_count = 0;
std::mutex g_lock;

template <int I>
void hooked(CPU& c) {
    Hook& h = g_hooks[I];
    {
        std::lock_guard lk(g_lock);
        const uint64_t from = c.x[30] - g_main.base;
        if (!h.each) h.calls[from]++;
        else if (h.shown++ < 300)
            log("inspect: %.1f s: call of %llx from %llx: %llx %llx %llx %llx", seconds(), ull(h.at), ull(from), ull(c.x[0]),
                ull(c.x[1]), ull(c.x[2]), ull(c.x[3]));
    }
    call(c, h.original);
}

template <int... I>
constexpr std::array<HleFn, sizeof...(I)> hook_table(std::integer_sequence<int, I...>) { return {hooked<I>...}; }
constexpr auto kHookTable = hook_table(std::make_integer_sequence<int, kHooks>());

void hook(uint64_t at, bool each) {
    if (g_hook_count == kHooks || at >= g_main.text) return;
    Hook& h = g_hooks[g_hook_count];
    h.at = at;
    h.each = each;
    h.original = hook_function(g_main.base + at, kHookTable[g_hook_count]);
    log("inspect: hook at %llx: %s", ull(at), h.original ? "ok" : "FAILED");
    if (h.original) g_hook_count++;
}

void report_counts() {
    std::lock_guard lk(g_lock);
    for (int k = 0; k < g_hook_count; k++) {
        Hook& h = g_hooks[k];
        std::string line;
        for (const auto& [from, n] : h.calls) {
            char b[40];
            std::snprintf(b, sizeof b, " %llx:%u", ull(from), n);
            line += b;
            if (line.size() > 1500) break;
        }
        if (!line.empty()) log("inspect: %.1f s: %llx called from%s", seconds(), ull(h.at), line.c_str());
        h.calls.clear();
    }
}

// ---- scripts ----

std::set<uint32_t> g_commands;  // the numbers the command looked for may have

// The number of the entry at `at` in its table: entries of the smallest size with which its neighbours are functions too.
// The table may start at the first gap before it, or have gaps: a number for each.
void command_numbers(uint64_t at) {
    auto fn = [](uint64_t a) {
        const uint64_t v = *reinterpret_cast<const uint64_t*>(g_main.base + a);
        return v >= g_main.base && v < g_main.base + g_main.text;
    };
    for (uint64_t size : {8, 16, 24, 32, 40, 48}) {
        bool all = true;
        for (uint64_t k = 1; k <= 4; k++) all = all && fn(at - k * size) && fn(at + k * size);
        if (!all) continue;
        uint64_t first = at;
        for (int gaps = 0; gaps <= 8 && first >= g_main.text + size; first -= size) {
            if (fn(first - size)) continue;
            if (!g_commands.insert(uint32_t((at - first) / size) & 0xFFF).second) continue;
            gaps++;
            log("inspect: commands' table from %llx, entries of %llu bytes: %llx is number %llx", ull(first), ull(size), ull(at),
                ull((at - first) / size));
        }
        return;
    }
    log("inspect: no table of functions at %llx", ull(at));
}

// Copies the game's memory by way of the system, which says when it is gone instead of ending the game.
bool copy(uint64_t from, void* to, size_t size) {
    iovec l{to, size}, r{reinterpret_cast<void*>(from), size};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == ssize_t(size);
}

bool resident(uint64_t at, size_t size) {
    static const size_t page = size_t(getpagesize());
    std::vector<unsigned char> v((size + page - 1) / page);
    if (mincore(reinterpret_cast<void*>(at), size, v.data()) != 0) return false;
    return std::any_of(v.begin(), v.end(), [](unsigned char b) { return b & 1; });
}

void script(uint64_t magic) {
    static std::set<uint64_t> known;
    uint32_t head[8];
    if (!copy(magic - 8, head, sizeof head)) return;
    const uint32_t size = head[1], sections = head[4];
    if (size < 64 || size > (4u << 20) || sections == 0 || sections > 16) {
        if (known.insert(magic).second)
            log("inspect: FLW0 at %llx: %08x %08x %08x %08x %08x %08x", ull(magic), head[0], head[1], head[2], head[3], head[4], head[5]);
        return;
    }
    std::vector<uint32_t> f(size / 4);
    if (!copy(magic - 8, f.data(), f.size() * 4)) return;
    uint64_t hash = size;
    for (uint32_t w : f) hash = (hash ^ w) * 0x100000001b3ull;
    if (!known.insert(hash).second) return;
    log("inspect: %.1f s: script at %llx, %u bytes, %u sections", seconds(), ull(magic - 8), size, sections);
    for (uint32_t s = 0; s < sections && 8 + 4 * s + 4 <= f.size(); s++) {
        const uint32_t *h = &f[8 + 4 * s], type = h[0], each = h[1], count = h[2], at = h[3];
        if (at >= size || uint64_t(each) * count > size - at) continue;
        const char* p = reinterpret_cast<const char*>(f.data()) + at;
        if (type == 0)  // procedures: the name first
            for (uint32_t k = 0; k < count && k < 12; k++) log("inspect:   procedure %.24s", p + k * each);
        if (type != 2) continue;
        std::vector<uint32_t> code(count);
        std::memcpy(code.data(), p, size_t(count) * 4);
        std::map<uint32_t, int> used;
        int shown = 0;
        for (uint32_t k = 0; k < count; k++) {
            if ((code[k] & 0xFFFF) != 8) continue;  // COMM
            const uint32_t number = code[k] >> 16;
            used[number]++;
            if (!g_commands.count(number & 0xFFF) || ++shown > 40) continue;
            std::string line;
            for (uint32_t i = k > 40 ? k - 40 : 0; i < k + 6 && i < count; i++) {
                char b[12];
                std::snprintf(b, sizeof b, " %08x", code[i]);
                line += b;
            }
            log("inspect:   command %x at %u:%s", number, k, line.c_str());
        }
        std::string line;
        for (const auto& [number, n] : used) {
            char b[24];
            std::snprintf(b, sizeof b, " %x:%d", number, n);
            if (line.size() < 1500) line += b;
        }
        log("inspect:   %u instructions, commands%s", count, line.c_str());
    }
}

void scan_scripts() {
    constexpr size_t kChunk = 1 << 20;
    std::vector<char> buf(kChunk);
    int found = 0;
    uint64_t read = 0;
    const double t = seconds();
    for (uint64_t a = 0x1000; ;) {
        const VmInfo v = vm_query(a);
        if (!v.size || v.addr + v.size <= a) break;
        const uint64_t end = v.addr + v.size;
        if (v.state == kMemHeap || v.state == kMemCodeData) {
            for (uint64_t at = v.addr; at < end; at += kChunk) {
                const size_t n = size_t(std::min<uint64_t>(kChunk, end - at));
                if (!resident(at, n) || !copy(at, buf.data(), n)) continue;
                read += n;
                for (size_t k = 8; k + 4 <= n; k += 4)
                    if (std::memcmp(buf.data() + k, "FLW0", 4) == 0) found++, script(at + k);
            }
        }
        a = end;
    }
    log("inspect: %.1f s: %d scripts in %llu MB, %.2f s", seconds(), found, ull(read >> 20), seconds() - t);
}

void run(const LoadedModule& m) {
    g_main = {m.base, m.info->text_size, m.info->data + m.info->data_size};
    std::string text = kDefault;
    if (std::ifstream f(plat::data_root() + "/inspect.txt"); f) text.assign(std::istreambuf_iterator<char>(f), {});
    log("inspect: build 17, %s", text == kDefault ? "as built" : "inspect.txt");
    bool scripts = false;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        std::istringstream l(line);
        std::string what, arg, count;
        l >> what >> arg >> count;
        if (what.empty() || arg.empty()) continue;
        const uint64_t at = std::strtoull(arg.c_str(), nullptr, 16);
        log("inspect: > %s %s", what.c_str(), arg.c_str());
        if (what == "strings") strings(arg);
        else if (at >= g_main.file) continue;
        else if (what == "words") words(at, std::strtoull(count.c_str(), nullptr, 10));
        else if (what == "callers") callers(at);
        else if (what == "refs") refs(at);
        else if (what == "count" || what == "trace") hook(at & ~3ull, what == "trace");
        else if (what == "scripts" && at >= g_main.text + 0x100 && at + 0x100 < g_main.file) scripts = true, command_numbers(at & ~7ull);
    }
    if (!scripts && !g_hook_count) return;
    std::thread([scripts] {
        for (int k = 1;; k++) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            report_counts();
            if (scripts && k % 20 == 0) scan_scripts();
        }
    }).detach();
}

}  // namespace nx::p3p_inspect
