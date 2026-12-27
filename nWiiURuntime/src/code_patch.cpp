#include "runtime/code_patch.h"

#include "runtime/patch_guard.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>

extern char** environ;

namespace nwii::runtime::code_patch {
namespace {

std::mutex g_mutex;
std::vector<Word> g_words;          // every installed word
std::vector<uint32_t> g_addresses;  // published to the patch guard

std::string trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

[[noreturn]] void fail(std::string_view name, const std::string& why) {
    throw std::runtime_error("code patch " + std::string(name) + ": " + why);
}

uint32_t hex(std::string_view name, std::string_view text) {
    const std::string t = trim(text);
    if (t.empty() || t.size() > 8) fail(name, "bad hex '" + t + "'");
    uint32_t v = 0;
    for (const char c : t) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) fail(name, "bad hex '" + t + "'");
        v = (v << 4) | static_cast<uint32_t>(std::isdigit(static_cast<unsigned char>(c))
                                                 ? c - '0'
                                                 : std::tolower(static_cast<unsigned char>(c)) - 'a' + 10);
    }
    return v;
}

bool readable_word(const GuestMemory& memory, uint32_t address, uint32_t& word) {
    try {
        word = memory.read32(address, address);
        return true;
    } catch (...) {
        return false;
    }
}

void publish_locked() {
    if (g_addresses.empty()) {
        set_patched_addresses(nullptr, 0);
    } else {
        set_patched_addresses(g_addresses.data(), static_cast<uint32_t>(g_addresses.size()));
    }
}

}  // namespace

Patch parse(std::string_view name, std::string_view spec) {
    Patch p;
    p.name = lower(trim(name));
    if (p.name.empty()) fail(name, "empty name");
    std::string s = trim(spec);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    size_t at = 0;
    while (at <= s.size()) {
        size_t end = s.find_first_of(",;", at);
        if (end == std::string::npos) end = s.size();
        const std::string item = trim(std::string_view(s).substr(at, end - at));
        at = end + 1;
        if (item.empty()) continue;
        const auto colon = item.find(':');
        const auto arrow = item.find('>');
        if (colon == std::string::npos || arrow == std::string::npos || arrow < colon)
            fail(p.name, "expected ADDR:OLD>NEW, got '" + item + "'");
        Word w;
        w.address = hex(p.name, std::string_view(item).substr(0, colon));
        w.old_word = hex(p.name, std::string_view(item).substr(colon + 1, arrow - colon - 1));
        w.new_word = hex(p.name, std::string_view(item).substr(arrow + 1));
        if (w.address & 3) fail(p.name, "address not word aligned");
        for (const auto& o : p.words)
            if (o.address == w.address) fail(p.name, "duplicate address");
        p.words.push_back(w);
    }
    if (p.words.empty()) fail(p.name, "no words");
    return p;
}

bool enabled_in(const char* own, const char* list, std::string_view name) {
    if (own != nullptr && *own != '\0' && std::string_view(own) != "0") return true;
    if (list == nullptr) return false;
    const std::string want = lower(std::string(name));
    std::string_view rest(list);
    while (!rest.empty()) {
        const size_t end = rest.find_first_of(",; ");
        const std::string item = lower(trim(rest.substr(0, end)));
        if (item == want || item == "all") return true;
        if (end == std::string_view::npos) break;
        rest.remove_prefix(end + 1);
    }
    return false;
}

bool install(GuestMemory& memory, const Patch& patch) {
    std::lock_guard lock(g_mutex);
    for (const auto& w : patch.words) {
        uint32_t word = 0;
        const bool ok = readable_word(memory, w.address, word);
        if (!ok || word != w.old_word) {
            std::fprintf(stderr,
                         "CODEPATCH %s NOT installed at=%08X: instruction %08X, expected %08X "
                         "(other game version?)\n",
                         patch.name.c_str(), w.address, ok ? word : 0u, w.old_word);
            return false;
        }
        for (const auto& o : g_words) {
            if (o.address == w.address) {
                std::fprintf(stderr, "CODEPATCH %s NOT installed at=%08X: address already patched\n",
                             patch.name.c_str(), w.address);
                return false;
            }
        }
    }
    for (const auto& w : patch.words) {
        memory.patch32(w.address, w.new_word);
        g_words.push_back(w);
        g_addresses.push_back(w.address);
        std::fprintf(stderr, "CODEPATCH %s installed at=%08X %08X -> %08X\n", patch.name.c_str(),
                     w.address, w.old_word, w.new_word);
    }
    publish_locked();
    return true;
}

size_t install_from_env(GuestMemory& memory) {
    constexpr std::string_view kPrefix = "NWIIU_CODE_PATCH_";
    std::vector<std::pair<std::string, std::string>> rows;
    for (char** e = environ; e != nullptr && *e != nullptr; ++e) {
        const std::string_view kv(*e);
        if (!kv.starts_with(kPrefix)) continue;
        const auto eq = kv.find('=');
        if (eq == std::string_view::npos || eq == kPrefix.size()) continue;
        rows.emplace_back(std::string(kv.substr(kPrefix.size(), eq - kPrefix.size())),
                          std::string(kv.substr(eq + 1)));
    }
    std::sort(rows.begin(), rows.end());
    const char* list = std::getenv("NWIIU_CODE_PATCHES");
    size_t count = 0;
    for (const auto& [upper, spec] : rows) {
        std::string own_name = "NWIIU_";
        for (const char c : upper)
            own_name.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        if (!enabled_in(std::getenv(own_name.c_str()), list, upper)) continue;
        try {
            if (install(memory, parse(upper, spec))) ++count;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "CODEPATCH row ignored: %s\n", e.what());
        }
    }
    return count;
}

std::vector<Word> installed() {
    std::lock_guard lock(g_mutex);
    return g_words;
}

void revert(GuestMemory& memory) {
    std::lock_guard lock(g_mutex);
    for (const auto& w : g_words) {
        uint32_t word = 0;
        if (readable_word(memory, w.address, word) && word == w.new_word)
            memory.patch32(w.address, w.old_word);
    }
}

void reapply(GuestMemory& memory) {
    std::lock_guard lock(g_mutex);
    for (const auto& w : g_words) {
        uint32_t word = 0;
        if (readable_word(memory, w.address, word) && word == w.old_word)
            memory.patch32(w.address, w.new_word);
    }
}

void restore_original(uint32_t page_address, uint8_t* page) {
    std::lock_guard lock(g_mutex);
    for (const auto& w : g_words) {
        if (w.address < page_address || w.address - page_address > 0x1000 - 4) continue;
        uint8_t* b = page + (w.address - page_address);
        const uint32_t now = (uint32_t{b[0]} << 24) | (uint32_t{b[1]} << 16) |
                             (uint32_t{b[2]} << 8) | uint32_t{b[3]};
        if (now != w.new_word) continue;
        b[0] = static_cast<uint8_t>(w.old_word >> 24);
        b[1] = static_cast<uint8_t>(w.old_word >> 16);
        b[2] = static_cast<uint8_t>(w.old_word >> 8);
        b[3] = static_cast<uint8_t>(w.old_word);
    }
}

void reset_for_tests() {
    std::lock_guard lock(g_mutex);
    g_words.clear();
    g_addresses.clear();
    publish_locked();
}

}  // namespace nwii::runtime::code_patch
