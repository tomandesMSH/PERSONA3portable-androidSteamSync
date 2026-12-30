// Persona 3 Portable (Nintendo Switch): what the shared runtime needs to know about the game.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#include <nx/game.h>
#include <nx/runtime.h>

#include "platform.h"
#include "callers.h"
#include "trophies.h"

#if defined(__ANDROID__)
#include <jni.h>
#endif

namespace nx {

constexpr uint64_t kP3pTitleId = 0x0100DCD01525A000ull;

const game::Info game::kInfo = {"p3p", "Persona 3 Portable", kP3pTitleId, "io.github.p3pandroid.steam", "private/p3p",
                                0 /* system resource size */, nullptr /* build ID: any version */};

namespace {

uint64_t g_main_base = 0, g_sdk_base = 0;
uint64_t g_abort_orig = 0, g_abort_msg_orig = 0, g_send_orig = 0;

bool readable(uint64_t p, uint64_t n) { return p >= 0x100000 && n <= 0x100000 && p + n < 0x7000000000ull; }

std::string guest_str(uint64_t p) {
    if (!p) return "(null)";
    if (!readable(p, 1)) return "(not a guest pointer)";
    const char* s = reinterpret_cast<const char*>(p);
    std::string out(s, strnlen(s, 300));
    for (char& ch : out)
        if (ch < 32 || ch > 126) ch = '.';
    return out;
}

std::string text_of(uint64_t p, uint64_t n) {
    std::string out, run;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(p);
    auto flush = [&] {
        if (run.size() >= 4 && out.size() < 600) {
            if (!out.empty()) out += " | ";
            out += run;
        }
        run.clear();
    };
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t ch = b[i];
        if (ch >= 32 && ch < 127) {
            run += char(ch);
            if (run.size() > 300) flush();
        } else {
            flush();
        }
    }
    flush();
    return out;
}

// The text in the buffers of an IPC request (the log service's messages, file paths and the like).
void note_request(uint64_t handle, uint64_t msg) {
    if (!readable(msg, 0x100)) return;
    const uint32_t* w = reinterpret_cast<const uint32_t*>(msg);
    const uint32_t type = w[0] & 0xFFFF, nstat = (w[0] >> 16) & 0xF, nsend = (w[0] >> 20) & 0xF,
                   nrecv = (w[0] >> 24) & 0xF, nexch = (w[0] >> 28) & 0xF;
    if (type != 4 && type != 6) return;
    size_t i = 2;
    if (w[1] >> 31) {
        const uint32_t sp = w[2];
        i = 3;
        if (sp & 1) i += 2;
        i += (sp >> 1) & 0xF;
        i += (sp >> 5) & 0xF;
    }
    std::string text;
    auto add = [&](uint64_t addr, uint64_t size) {
        if (size == 0 || size > 0x2000 || !readable(addr, size)) return;
        const std::string t = text_of(addr, size);
        if (t.empty()) return;
        if (!text.empty()) text += " ## ";
        text += t;
    };
    for (uint32_t k = 0; k < nstat && i + 2 <= 64; k++, i += 2) {
        const uint64_t addr = uint64_t(w[i + 1]) | (uint64_t((w[i] >> 12) & 0xF) << 32) | (uint64_t((w[i] >> 6) & 7) << 36);
        add(addr, w[i] >> 16);
    }
    for (uint32_t k = 0; k < nsend + nrecv + nexch && i + 3 <= 64; k++, i += 3) {
        if (k >= nsend) continue;
        const uint64_t size = uint64_t(w[i]) | (uint64_t((w[i + 2] >> 24) & 0xF) << 32);
        const uint64_t addr = uint64_t(w[i + 1]) | (uint64_t((w[i + 2] >> 28) & 0xF) << 32) |
                              (uint64_t((w[i + 2] >> 2) & 7) << 36);
        add(addr, size);
    }
    if (text.size() < 6) return;
    static int logged = 0;
    if (logged++ < 80)
        log("p3p: ipc text (handle %llx, type %u): %s", (unsigned long long)handle, type, text.substr(0, 400).c_str());
}

void send_hook(CPU& c) {
    note_request(c.x[0], c.x[1]);
    call(c, g_send_orig);
}

void abort_hook(CPU& c) {
    log("p3p: ABORT expr=\"%s\" func=\"%s\" file=\"%s\" line=%d, from %s", guest_str(c.x[0]).c_str(),
        guest_str(c.x[1]).c_str(), guest_str(c.x[2]).c_str(), int(c.x[3]), describe(c.x[30]).c_str());
    if (g_abort_orig) call(c, g_abort_orig);
}

void abort_msg_hook(CPU& c) {
    log("p3p: ABORT+msg expr=\"%s\" func=\"%s\" file=\"%s\" line=%d fmt=\"%s\", from %s", guest_str(c.x[0]).c_str(),
        guest_str(c.x[1]).c_str(), guest_str(c.x[2]).c_str(), int(c.x[3]), guest_str(c.x[4]).c_str(),
        describe(c.x[30]).c_str());
    if (g_abort_msg_orig) call(c, g_abort_msg_orig);
}

// A PLT stub is: adrp x16, page / ldr x17, [x16, #off] / add x16, x16, #off / br x17. `target` is what its GOT slot
// holds: the function the import was linked to.
bool plt_target(uint64_t stub, uint64_t& got, uint64_t& target) {
    const uint32_t* w = reinterpret_cast<const uint32_t*>(stub);
    if ((w[0] & 0x9F00001Fu) != 0x90000010u) return false;
    if ((w[1] & 0xFFC003FFu) != 0xF9400211u) return false;
    if (w[3] != 0xD61F0220u) return false;
    int64_t imm = (int64_t((w[0] >> 5) & 0x7FFFFu) << 2) | int64_t((w[0] >> 29) & 3u);
    if (imm & 0x100000) imm -= 0x200000;
    const uint64_t page = (stub & ~uint64_t(0xFFF)) + uint64_t(imm * 4096);
    got = page + uint64_t((w[1] >> 10) & 0xFFFu) * 8;
    target = *reinterpret_cast<const uint64_t*>(got);
    return true;
}

// The audio functions the game imports, by name, out of its PLT.
void scan_plt() {
    int decoded = 0, shown = 0;
    for (uint64_t off = 0x38b000; off < 0x38e000; off += 16) {
        uint64_t got = 0, target = 0;
        if (!plt_target(g_main_base + off, got, target) || !target) continue;
        decoded++;
        const std::string d = describe(target);
        if (d.find("5audio") != std::string::npos && shown < 60) {
            shown++;
            log("p3p: PLT main+%llx -> %s", (unsigned long long)off, d.c_str());
        }
    }
    log("p3p: PLT scan: %d stubs decoded, %d audio shown", decoded, shown);
}

void glslc_fail(CPU& c) {
    static int n = 0;
    if (n++ < 20)
        log("p3p: %s called from %s (x0=%llx x1=%llx x2=%llx): run-time shader compilation is not supported",
            hle_current_name(), describe(c.x[30]).c_str(), (unsigned long long)c.x[0], (unsigned long long)c.x[1],
            (unsigned long long)c.x[2]);
    c.x[0] = 0;
}

void glslc_nop(CPU& c) {
    static int n = 0;
    if (n++ < 20) log("p3p: %s called from %s", hle_current_name(), describe(c.x[30]).c_str());
    c.x[0] = 0;
}

void fputs_logged(CPU& c) {
    static const uint64_t real = find_symbol("fputs");
    const char* s = reinterpret_cast<const char*>(c.x[0]);
    if (s) {
        std::string line(s, strnlen(s, 1024));
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        log("[guest fputs] %s", line.c_str());
    }
    if (real) call(c, real);
    else c.x[0] = 0;
}

// ---- mod CPKs ------------------------------------------------------------------------------------------------------
// The Switch plugin "modCPK" (a Skyline plugin: exefs/subsdk9 + romfs/plugins/libmodCPK.nro, which the Mod Manager cannot
// run) makes the game bind three more CPKs next to its own: app0:/data/mod.cpk, mod_extra.cpk and mod_bgm.cpk. Music mods
// such as "P3P Music Replacer" are only a mod_bgm.cpk and depend on it. This is what the plugin does (read from its code):
//   - it replaces the game's function at main+0x1e6280, which binds one CPK: f(x0, x1, path in x2). Before the game's own
//     bind it calls the original once for each extra path, with the same x0 and x1; the first bound wins in CRI, so the
//     mods' files come before the game's;
//   - it writes the instruction 0x14000024 (b +0x90) at main+0x1c5424.
// Here it only acts when an active mod has one of the three files (mods/<Name>/romfs/data/<file>), the call to the
// original stays as it was for the game's own CPK, and the extra binds happen only if x2 looks like a CPK path.
// The two addresses are those of the game's version 1.0.0, which the plugin was made for. NX_MODCPK=0 turns it off;
// NX_MODCPK_PATCH=0 / force skips / forces the instruction patch.
constexpr uint64_t kCpkBindOffset = 0x1e6280, kCpkPatchOffset = 0x1c5424;
constexpr uint32_t kCpkPatchWord = 0x14000024;  // b +0x90
const char* const kModCpkPath[3] = {"app0:/data/mod.cpk", "app0:/data/mod_extra.cpk", "app0:/data/mod_bgm.cpk"};
const char* const kModCpkRel[3] = {"data/mod.cpk", "data/mod_extra.cpk", "data/mod_bgm.cpk"};
uint64_t g_cpk_bind_orig = 0;
bool g_modcpk_have[3] = {};

// The branch distance in bytes of a conditional branch (b.cond, cbz/cbnz, tbz/tbnz); 0 when `w` is not one.
int64_t cond_branch_distance(uint32_t w) {
    auto sx = [](uint32_t v, int bits) { return int64_t(v ^ (1u << (bits - 1))) - int64_t(1u << (bits - 1)); };
    if ((w & 0xff000010u) == 0x54000000u) return sx((w >> 5) & 0x7ffffu, 19) * 4;
    if ((w & 0x7e000000u) == 0x34000000u) return sx((w >> 5) & 0x7ffffu, 19) * 4;
    if ((w & 0x7e000000u) == 0x36000000u) return sx((w >> 5) & 0x3fffu, 14) * 4;
    return 0;
}

// "app0:/....cpk" in guest memory.
bool looks_like_cpk_path(uint64_t p) {
    if (!readable(p, 1)) return false;
    const char* s = reinterpret_cast<const char*>(p);
    const size_t n = strnlen(s, 300);
    if (n < 11 || n >= 300 || std::strncmp(s, "app0:/", 6) != 0) return false;
    const char* e = s + n - 4;
    return e[0] == '.' && (e[1] | 32) == 'c' && (e[2] | 32) == 'p' && (e[3] | 32) == 'k';
}

void cpk_bind_hook(CPU& c) {
    static int seen = 0;
    const uint64_t path = c.x[2];
    if (!looks_like_cpk_path(path)) {  // not the function it was taken for: the game goes on as it was
        if (seen++ < 3) log("p3p: modcpk: bind hook called with x2=%s, not a CPK path: passed through", guest_str(path).c_str());
        call(c, g_cpk_bind_orig);
        return;
    }
    uint64_t saved[8];
    for (int k = 0; k < 8; k++) saved[k] = c.x[k];
    const uint64_t lr = c.x[30];
    if (seen++ < 6) log("p3p: modcpk: the game binds %s", guest_str(path).c_str());
    for (int i = 0; i < 3; i++) {
        if (!g_modcpk_have[i]) continue;
        for (int k = 0; k < 8; k++) c.x[k] = saved[k];
        c.x[2] = reinterpret_cast<uint64_t>(kModCpkPath[i]);
        c.x[30] = lr;
        call(c, g_cpk_bind_orig);
    }
    for (int k = 0; k < 8; k++) c.x[k] = saved[k];  // the game's own bind, exactly as it was called
    c.x[30] = lr;
    call(c, g_cpk_bind_orig);
}

// Which of the three CPKs an active mod has (the Mod Manager's folders: mods/<Name>/romfs/..., names starting with '.' or '_'
// are off).
bool scan_mod_cpks() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = fs::path(plat::data_root()) / "mods";
    if (!fs::is_directory(root, ec)) return false;
    bool any = false;
    for (const auto& e : fs::directory_iterator(root, ec)) {
        if (!e.is_directory(ec)) continue;
        const std::string name = e.path().filename().string();
        if (name.empty() || name[0] == '.' || name[0] == '_') continue;
        for (int i = 0; i < 3; i++) {
            if (fs::is_regular_file(e.path() / "romfs" / kModCpkRel[i], ec)) {
                g_modcpk_have[i] = true;
                any = true;
            }
        }
    }
    return any;
}

// A plausible first instruction of a function: it makes room on the stack (sub sp, sp, #imm; stp / str with a pre-indexed sp).
bool plausible_entry(uint32_t w) {
    return (w & 0xFF8003FFu) == 0xD10003FFu     // sub sp, sp, #imm
           || (w & 0xFFC003E0u) == 0xA98003E0u  // stp xA, xB, [sp, #imm]!
           || (w & 0xFFE00FE0u) == 0xF8000FE0u; // str xA, [sp, #imm]!
}

struct CpkBindCall {
    uint64_t target;
    int count;
};

// The game's own calls that bind a CPK, found without the plugin's offsets (they belong to the game version the plugin was
// made for): `adrp xN / add xN, xN, #off` loading an "app0:/....cpk" string into x2, then a bl a few instructions later.
// The function those calls go to is the one the plugin hooks (its path is in x2). `str_at(addr)` gives the string at a
// guest address, or null when it is not in the module's read-only data.
template <class StrAt>
std::vector<CpkBindCall> scan_cpk_binds(const uint32_t* w, size_t n, uint64_t base, StrAt str_at, std::vector<std::string>* strings) {
    std::vector<CpkBindCall> out;
    for (size_t i = 0; i + 2 < n; i++) {
        const uint32_t a = w[i];
        if ((a & 0x9F000000u) != 0x90000000u) continue;  // adrp
        const uint32_t rd = a & 31;
        int64_t imm = int64_t(((a >> 5) & 0x7FFFFu) << 2 | ((a >> 29) & 3u));
        if (imm & 0x100000) imm -= 0x200000;
        const uint64_t page = ((base + 4 * i) & ~uint64_t(0xFFF)) + uint64_t(imm * 4096);
        for (size_t j = i + 1; j <= i + 4 && j < n; j++) {
            const uint32_t b = w[j];
            if ((b & 0xFF800000u) != 0x91000000u || ((b >> 5) & 31) != rd) continue;  // add xN, xrd, #imm
            const uint64_t addr = page + (uint64_t((b >> 10) & 0xFFF) << (((b >> 22) & 1) ? 12 : 0));
            const char* str = str_at(addr);
            if (!str || std::strncmp(str, "app0:/", 6) != 0 || !std::strstr(str, ".cpk")) break;
            if (strings && strings->size() < 24 && std::find(strings->begin(), strings->end(), str) == strings->end())
                strings->push_back(str);
            if ((b & 31) != 2) break;  // the path is the third argument
            for (size_t k = j + 1; k <= j + 8 && k < n; k++) {
                if ((w[k] & 0xFC000000u) != 0x94000000u) continue;  // bl
                int64_t d = int64_t(w[k] & 0x3FFFFFFu);
                if (d & 0x2000000) d -= 0x4000000;
                const uint64_t target = base + 4 * k + uint64_t(d * 4);
                bool found = false;
                for (auto& c : out)
                    if (c.target == target) {
                        c.count++;
                        found = true;
                    }
                if (!found) out.push_back({target, 1});
                break;
            }
            break;
        }
    }
    return out;
}

void log_words(const char* what, uint64_t from, int count) {
    for (int i = 0; i < count; i += 8) {
        char line[160];
        int len = std::snprintf(line, sizeof line, "p3p: modcpk: %s %llx:", what, (unsigned long long)(from + 4 * i));
        for (int k = i; k < i + 8 && k < count && len < 140; k++)
            len += std::snprintf(line + len, sizeof line - len, " %08x", *reinterpret_cast<const uint32_t*>(from + 4 * k));
        log("%s", line);
    }
}

void install_mod_cpk() {
    if (const char* off = std::getenv("NX_MODCPK"); off && off[0] == '0') return;
    if (!scan_mod_cpks()) return;  // no mod needs it: the game is left exactly as it is
    log("p3p: modcpk: mods have mod.cpk=%d mod_extra.cpk=%d mod_bgm.cpk=%d", g_modcpk_have[0], g_modcpk_have[1],
        g_modcpk_have[2]);
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    if (!m || kCpkBindOffset + 16 > m->info->text_size || kCpkPatchOffset + 4 > m->info->text_size) {
        log("p3p: modcpk: the game's main is not the one the plugin was made for: not installed");
        return;
    }
    const uint64_t text = m->base + m->info->text;
    const uint64_t plugin_bind = text + kCpkBindOffset, patch_site = text + kCpkPatchOffset;
    log_words("plugin bind (main+1e6280 - 0x20)", plugin_bind - 0x20, 16);
    log_words("plugin patch site (main+1c5424 - 0x10)", patch_site - 0x10, 12);

    // 1. The function found from the game's own calls (works on any version of the game).
    const uint64_t ro_lo = m->base + m->info->ro, ro_hi = ro_lo + m->info->ro_size;
    const uint64_t da_lo = m->base + m->info->data, da_hi = da_lo + m->info->data_size;
    auto str_at = [&](uint64_t a) -> const char* {
        const uint64_t hi = (a >= ro_lo && a < ro_hi) ? ro_hi : (a >= da_lo && a < da_hi) ? da_hi : 0;
        if (!hi || hi - a < 12) return nullptr;
        const char* str = reinterpret_cast<const char*>(a);
        return strnlen(str, std::min<uint64_t>(200, hi - a)) < 200 ? str : nullptr;
    };
    std::vector<std::string> strings;
    std::vector<CpkBindCall> calls = scan_cpk_binds(reinterpret_cast<const uint32_t*>(text), m->info->text_size / 4, text,
                                                    str_at, &strings);
    std::sort(calls.begin(), calls.end(), [](const CpkBindCall& x, const CpkBindCall& y) { return x.count > y.count; });
    for (const auto& s : strings) log("p3p: modcpk: the game loads the string %s", s.c_str());
    for (size_t i = 0; i < calls.size() && i < 5; i++)
        log("p3p: modcpk: %d call(s) bind a CPK through main+%llx (first %08x)", calls[i].count,
            (unsigned long long)(calls[i].target - text), *reinterpret_cast<const uint32_t*>(calls[i].target));
    uint64_t target = 0;
    bool from_plugin = false;
    if (!calls.empty() && (calls.size() == 1 || calls[0].count >= 2 * calls[1].count) &&
        plausible_entry(*reinterpret_cast<const uint32_t*>(calls[0].target)))
        target = calls[0].target;
    // 2. The plugin's own address, when the instruction there starts a function.
    if (!target && plausible_entry(*reinterpret_cast<const uint32_t*>(plugin_bind))) {
        target = plugin_bind;
        from_plugin = true;
    }
    // Some P3P 1.0.0 executables place the plugin's recorded address 0x10 bytes
    // into the function prologue. The log's instruction window then looks like:
    //   main+1e6270: sub sp, sp, #0x50   (real entry)
    //   main+1e6274: stp x29, x30, [sp, #0x10]
    //   main+1e6278: add x29, sp, #0x10
    //   main+1e6280: stp x22, x21, [sp, #0x50]
    // Hook the actual entry only when that preceding instruction is a plausible
    // prologue. Do NOT treat it as the plugin's exact address: its separate
    // instruction patch has a different version-specific offset and must remain
    // disabled for this fallback.
    if (!target && plugin_bind >= text + 0x10 &&
        plausible_entry(*reinterpret_cast<const uint32_t*>(plugin_bind - 0x10))) {
        const uint32_t entry = *reinterpret_cast<const uint32_t*>(plugin_bind - 0x10);
        const uint32_t save_fp_lr = *reinterpret_cast<const uint32_t*>(plugin_bind - 0x0c);
        const uint32_t set_fp = *reinterpret_cast<const uint32_t*>(plugin_bind - 0x08);
        if ((entry & 0xFF8003FFu) == 0xD10003FFu &&
            (save_fp_lr & 0xFFC003E0u) == 0xA90003E0u &&
            (set_fp & 0xFFC003FFu) == 0x910003FDu) {
            target = plugin_bind - 0x10;
            log("p3p: modcpk: using verified function prologue at main+%llx (plugin address is +0x10 inside it)",
                (unsigned long long)(target - text));
        }
    }
    if (!target) {
        log("p3p: modcpk: no function to hook was found (this game version is not the one the plugin was made for): "
            "the mod's CPK is not loaded");
        return;
    }
    if (target == plugin_bind) from_plugin = true;
    log("p3p: modcpk: hooking the CPK bind at main+%llx%s", (unsigned long long)(target - text),
        from_plugin ? " (the plugin's address)" : "");

    // The plugin's one-instruction patch belongs to the plugin's game version: only with its address for the hook.
    const uint32_t at = *reinterpret_cast<const uint32_t*>(patch_site);
    const char* mode = std::getenv("NX_MODCPK_PATCH");  // 0: skip, force: always
    if (at == kCpkPatchWord) {
        log("p3p: modcpk: the patch is already there");
    } else if ((mode && mode[0] == '0') || (!from_plugin && !(mode && std::strcmp(mode, "force") == 0))) {
        log("p3p: modcpk: instruction patch left out (main+%llx holds %08x)", (unsigned long long)kCpkPatchOffset, at);
    } else {
        log("p3p: modcpk: patch main+%llx: %08x -> %08x: %s", (unsigned long long)kCpkPatchOffset, at, kCpkPatchWord,
            patch_guest_word(patch_site, kCpkPatchWord) ? "ok" : "FAILED");
    }
    g_cpk_bind_orig = hook_function(target, cpk_bind_hook);
    log("p3p: modcpk: hook of the CPK bind: %s", g_cpk_bind_orig ? "ok" : "FAILED");
}

// ---- trophies (trophies.h) ------------------------------------------------------------------------------------

uint64_t g_trophy_event_orig = 0, g_trophy_award_orig = 0;
std::atomic<uint64_t> g_trophies{0};  // awarded and not collected yet, a bit each

// What the activity has to say (Steam) waits here until the log can be opened: it starts before the runtime does.
std::mutex g_activity_lock;
bool g_activity_ready = false;
std::vector<std::string> g_activity_lines;

void activity_log(const std::string& line) {
    std::lock_guard lk(g_activity_lock);
    if (g_activity_ready) log("%s", line.c_str());
    else g_activity_lines.push_back(line);
}

void activity_log_ready() {
    std::lock_guard lk(g_activity_lock);
    g_activity_ready = true;
    for (const std::string& line : g_activity_lines) log("%s", line.c_str());
    g_activity_lines.clear();
}

// Only for the log: whether the game reports a thing at all, trophy or not.
void trophy_event_hook(CPU& c) {
    log("p3p: event %u, value %u, count %u (lr %s)", uint32_t(c.x[0]), uint32_t(c.x[1]), uint32_t(c.x[2]), describe(c.x[30]).c_str());
    call(c, g_trophy_event_orig);
}

// The game awards a trophy each time its condition holds, also when the save had met it before: that counts too.
void trophy_award_hook(CPU& c) {
    const uint32_t trophy = uint32_t(c.x[0]);
    log("p3p: trophy %u", trophy);
    if (trophy >= 1 && trophy <= 35) g_trophies.fetch_or(1ull << trophy);
    call(c, g_trophy_award_orig);
}

// The code around every place that reports an event or awards a trophy, and around the callers of those functions, to
// find out from a log why the game does not report what happens in battles. On the first look only, before the hooks.
void log_trophy_callers(const LoadedModule& m) {
    using namespace p3p_callers;
    const uint32_t* text = reinterpret_cast<const uint32_t*>(m.base);
    const uint64_t size = m.info->text_size;
    // Each with the entry before it that sets a default argument and jumps to it.
    std::vector<uint64_t> targets = {p3p_trophies::kEvent - 0x10, p3p_trophies::kEvent, p3p_trophies::kAward - 0x10,
                                     p3p_trophies::kAward};
    for (int level = 1; level <= 2; level++) {
        std::vector<uint64_t> starts;
        size_t shown = 0;
        for (uint64_t at : sites(text, size, targets)) {
            if (++shown > 200) break;
            const uint64_t from = start(text, at);
            if (std::find(starts.begin(), starts.end(), from) == starts.end()) starts.push_back(from);
            log("p3p: caller %d: %llx -> %llx, in %llx", level, (unsigned long long)at,
                (unsigned long long)branch(text[at / 4], at), (unsigned long long)from);
            const uint64_t first = at > 4 * 48 ? at - 4 * 48 : 0;
            for (uint64_t k = first; k < at + 4 * 16 && k + 32 <= size; k += 32) {
                const uint32_t* w = text + k / 4;
                log("p3p: code %llx: %08x %08x %08x %08x %08x %08x %08x %08x", (unsigned long long)k, w[0], w[1], w[2], w[3],
                    w[4], w[5], w[6], w[7]);
            }
        }
        // Tables of functions (the scripts' commands) hold their addresses.
        for (uint64_t at = (size + 7) & ~7ull; at + 8 <= m.info->data + m.info->data_size; at += 8) {
            const uint64_t v = *reinterpret_cast<const uint64_t*>(m.base + at) - m.base;
            if (v < size && (std::find(targets.begin(), targets.end(), v) != targets.end() ||
                             std::find(starts.begin(), starts.end(), v) != starts.end()))
                log("p3p: pointer %d: %llx holds %llx", level, (unsigned long long)at, (unsigned long long)v);
        }
        targets = starts;
    }
}

void install_trophies() {
    using namespace p3p_trophies;
    const LoadedModule* m = g_main_base ? module_at(g_main_base) : nullptr;
    bool known = m && m->info->text == 0 && m->info->text_size == kTextSize;
    if (known)
        for (const Word& w : kExpected) known = known && *reinterpret_cast<const uint32_t*>(m->base + w.at) == w.value;
    if (!known) {
        log("p3p: trophies: another version of the game: not detected");
        return;
    }
    log_trophy_callers(*m);
    g_trophy_award_orig = hook_function(g_main_base + kAward, trophy_award_hook);
    g_trophy_event_orig = hook_function(g_main_base + kEvent, trophy_event_hook);
    log("p3p: trophies: %s, events: %s", g_trophy_award_orig ? "ok" : "FAILED", g_trophy_event_orig ? "ok" : "FAILED");
}

void hid_nop(CPU& c) { c.x[0] = 0; }

}  // namespace

NX_HLE("fputs", fputs_logged);

NX_HLE("glslcInitialize", glslc_fail);
NX_HLE("glslcCompile", glslc_fail);
NX_HLE("glslcCompilePreSpecialized", glslc_fail);
NX_HLE("glslcCompileSpecialized", glslc_fail);
NX_HLE("glslcFinalize", glslc_nop);
NX_HLE("glslcSetAllocator", glslc_nop);
NX_HLE("glslcGetDefaultOptions", glslc_nop);
NX_HLE("glslcGetVersion", glslc_nop);

// P3P reads touch through nn::hid's gesture API, which the runtime does not provide yet: no gestures for now.
NX_HLE("_ZN2nn3hid17InitializeGestureEv", hid_nop);
NX_HLE("_ZN2nn3hid16GetGestureStatesEPNS0_12GestureStateEi", hid_nop);

void game::after_init() {
    log("p3p: after_init");
    setenv("NX_DUMP_SHADER_MISSES", "1", 0);
      {   // P3P's window origin: Vulkan's own viewport mapping, the final picture turned over (nvn_draw.cpp origin_flags)
        const std::string flags_path = plat::data_root() + "/live_flags.txt";
        if (FILE* f = plat::fopen_utf8(flags_path, "rb")) {
            std::fclose(f);  // already there: left as the player has it
        } else if (FILE* w = plat::fopen_utf8(flags_path, "wb")) {
            std::fputs("vp_noflip present_flip\n", w);
            std::fclose(w);
        }
    }
#if defined(__ANDROID__)
    // Android render defaults, from the P5R branch and measured on a Helio G99 (Mali-G57) through config.txt, where
    // each NX_* line still wins (setenv without overwrite; config.txt is already in the environment here):
    // - NX_IMAGE_STORAGE=0: colour images without STORAGE usage keep the GPU's framebuffer compression (nvn_image.cpp);
    // - NX_CLEARS_V2=1: pending clears become loadOps instead of standalone transfer clears (nvn_clears.cpp);
    // - NX_EXP_NO_WB=1: no CPU write-back of compute results the GPU already reads in place (nvn_written.cpp).
    setenv("NX_IMAGE_STORAGE", "0", 0);
    setenv("NX_CLEARS_V2", "1", 0);
    setenv("NX_EXP_NO_WB", "1", 0);
#endif
    if (const LoadedModule* m = module_at(find_symbol("nnMain"))) g_main_base = m->base;
    if (const LoadedModule* s = module_at(find_symbol("nnosInitialize"))) g_sdk_base = s->base;
    auto hook = [](const char* sym, uint64_t fallback, void (*fn)(CPU&), uint64_t& orig, const char* what) {
        uint64_t a = find_symbol(sym);
        if (!a && g_sdk_base) a = g_sdk_base + fallback;
        orig = a ? hook_function(a, fn) : 0;
        log("p3p: hook %s: %s", what, orig ? "ok" : "FAILED");
    };
    hook("_ZN2nn4diag6detail9AbortImplEPKcS3_S3_i", 0x8d9f0, abort_hook, g_abort_orig, "AbortImpl");
    hook("_ZN2nn4diag6detail9AbortImplEPKcS3_S3_iS3_z", 0x8d980, abort_msg_hook, g_abort_msg_orig, "AbortImpl(msg)");
    // IPC text tracing is diagnostic-only. Keep it off in normal play to avoid inspecting and allocating strings
    // for every guest IPC request; set P3P_TRACE_IPC=1 in config.txt when troubleshooting.
    if (const char* trace = std::getenv("P3P_TRACE_IPC"); trace && trace[0] == '1')
        hook("_ZN2nn2sf4hipc15SendSyncRequestENS_3svc6HandleEPvm", 0x13f290, send_hook, g_send_orig, "SendSyncRequest");
    if (g_main_base) scan_plt();
    install_mod_cpk();
    install_trophies();
    activity_log_ready();
}
void game::renderer_start() { log("p3p: renderer_start"); }
void game::first_frame() { log("p3p: first_frame"); }

#if defined(__ANDROID__)
// The trophies to unlock that no earlier call gave, a bit each: those the game awarded and those the loaded save had
// reached already. GameActivity asks twice a second while Steam is on, always on the same thread.
extern "C" JNIEXPORT jlong JNICALL Java_io_github_p3pandroid_GameActivity_nativeTrophies(JNIEnv*, jclass) {
    using namespace p3p_trophies;
    static Looks looks;
    static uint64_t given = 0;
    if (!g_trophy_award_orig) return 0;
    const uint8_t* state = *reinterpret_cast<const uint8_t* const*>(g_main_base + kSavePointer);
    if (state) {  // the counters, when they change
        static uint32_t shown[6] = {};
        const uint32_t* now = reinterpret_cast<const uint32_t*>(state + kCounters + 0xc8);
        uint32_t copy[6];
        std::memcpy(copy, now, sizeof copy);
        if (std::memcmp(shown, copy, sizeof copy) != 0) {
            std::memcpy(shown, copy, sizeof copy);
            log("p3p: save: fusions %u, links %u, leads %x, all-out %u, weaknesses %u, bought %u", copy[0], copy[1], copy[2],
                copy[3], copy[4], copy[5]);
        }
    }
    const uint64_t past =
        looks.look(state ? reached(reinterpret_cast<const uint32_t*>(state + kCounters)) : 0) & ~given;
    if (past) log("p3p: trophies the save had reached: %llx", (unsigned long long)past);
    const uint64_t fresh = (g_trophies.exchange(0) | past) & ~given;
    given |= fresh;
    return jlong(fresh);
}

extern "C" JNIEXPORT void JNICALL Java_io_github_p3pandroid_GameActivity_nativeLog(JNIEnv* env, jclass, jstring line) {
    const char* s = env->GetStringUTFChars(line, nullptr);
    if (!s) return;
    activity_log(s);
    env->ReleaseStringUTFChars(line, s);
}
#endif

}  // namespace nx
