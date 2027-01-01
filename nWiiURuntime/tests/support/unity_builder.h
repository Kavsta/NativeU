#pragma once
// Synthetic Unity 4.x serialized-file builder for tests (format 9; layout in runtime/unity_assets.h).
// Everything here is made up: struct words, programs, names. No game data.
#include <cstdint>
#include <string>
#include <vector>

namespace unity_fx {

inline void be32(std::vector<uint8_t>& o, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) o.push_back(static_cast<uint8_t>(v >> s));
}
inline void put32(std::vector<uint8_t>& o, uint32_t v, bool big) {
    if (big) {
        be32(o, v);
    } else {
        for (int s = 0; s <= 24; s += 8) o.push_back(static_cast<uint8_t>(v >> s));
    }
}
inline void put16(std::vector<uint8_t>& o, uint16_t v, bool big) {
    if (big) {
        o.push_back(static_cast<uint8_t>(v >> 8));
        o.push_back(static_cast<uint8_t>(v));
    } else {
        o.push_back(static_cast<uint8_t>(v));
        o.push_back(static_cast<uint8_t>(v >> 8));
    }
}

// One struct part: `regs` (padded with zeros to the size word), size word, pointer word, then `tail` bytes
// (the struct's remaining fields + arrays + names in the real thing; any bytes here).
inline std::vector<uint8_t> part(const std::vector<uint32_t>& regs, uint32_t size_word, uint32_t psize,
                                 size_t tail) {
    std::vector<uint8_t> o;
    for (uint32_t i = 0; i < size_word; ++i) be32(o, i < regs.size() ? regs[i] : 0);
    be32(o, psize);
    be32(o, 0x02DBE168);  // pointer: any value, never part of the key
    for (size_t i = 0; i < tail; ++i) o.push_back(static_cast<uint8_t>(0x5A ^ i));
    return o;
}

// GX2 vertex registers with the unused-slot fill (no out ids, `sem` semantics).
inline std::vector<uint32_t> vs_regs(uint32_t sem = 1) {
    std::vector<uint32_t> r(52, 0);
    r[0] = 0x103;
    r[3] = 1;
    for (int i = 4; i < 14; ++i) r[i] = 0xFFFFFFFF;
    r[4] = 0xFFFFFF00;
    r[15] = 0xFFFFFFFC;
    r[16] = sem;
    for (int i = 17; i < 49; ++i) r[i] = static_cast<uint32_t>(i - 17) < sem ? static_cast<uint32_t>(i - 17) : 0xFF;
    r[50] = 0x0E;
    r[51] = 0x10;
    return r;
}

inline std::vector<uint8_t> blob(const std::vector<uint32_t>& vregs, const std::vector<uint8_t>& vprog,
                                 const std::vector<uint32_t>& pregs, const std::vector<uint8_t>& pprog,
                                 size_t vtail = 0x40, size_t ptail = 0x21) {
    const auto v = part(vregs, 52, static_cast<uint32_t>(vprog.size()), vtail);
    const auto p = part(pregs, 41, static_cast<uint32_t>(pprog.size()), ptail);
    std::vector<uint8_t> o;
    be32(o, 0xCAFEEFAC);
    be32(o, static_cast<uint32_t>(v.size()));
    be32(o, static_cast<uint32_t>(p.size()));
    o.insert(o.end(), v.begin(), v.end());
    o.insert(o.end(), p.begin(), p.end());
    o.insert(o.end(), vprog.begin(), vprog.end());
    o.insert(o.end(), pprog.begin(), pprog.end());
    return o;
}

// bytes -> 'a'..'p' nibble letters, high nibble first, a newline every `line` letters
inline std::string nibbles(const std::vector<uint8_t>& b, size_t line = 128) {
    std::string s;
    size_t letters = 0;
    for (const uint8_t x : b) {
        for (const int n : {x >> 4, x & 15}) {
            s.push_back(static_cast<char>('a' + n));
            if (line != 0 && ++letters % line == 0) s.push_back('\n');
        }
    }
    return s;
}

// A compiled ShaderLab text with one pass per blob: the vertex SubProgram holds the blob, the fragment one is
// the empty placeholder. `extra` goes before the closing brace (damaged strings in tests).
inline std::string script(const std::vector<std::vector<uint8_t>>& blobs, const std::string& extra = {}) {
    std::string s = "Shader \"Test/Synthetic\" {\nProperties {\n _MainTex (\"Base\", 2D) = \"white\" {}\n}\nSubShader {\n";
    for (const auto& b : blobs) {
        s += " Pass {\nProgram \"vp\" {\nSubProgram \"cafe \" {\nKeywords { \"A_ON\" }\n\"!!CAFE\n" + nibbles(b) +
             "\"\n}\n}\nProgram \"fp\" {\nSubProgram \"cafe \" {\n\"!!CAFE\n\"\n}\n}\n }\n";
    }
    s += extra + "}\n}\n";
    return s;
}

inline void aligned_string(std::vector<uint8_t>& o, const std::string& s, bool big) {
    put32(o, static_cast<uint32_t>(s.size()), big);
    o.insert(o.end(), s.begin(), s.end());
    while (o.size() % 4 != 0) o.push_back(0);
}

// Shader object: m_Name, m_Script, m_PathName, an empty dependency array, m_ShaderIsBaked.
inline std::vector<uint8_t> shader_object(const std::string& name, const std::string& text, bool big = true) {
    std::vector<uint8_t> o;
    aligned_string(o, name, big);
    aligned_string(o, text, big);
    aligned_string(o, "", big);
    put32(o, 0, big);
    put32(o, 1, big);
    return o;
}

struct Object {
    uint16_t cls = 48;
    std::vector<uint8_t> data;
};

struct FileOptions {
    std::string version = "4.3.7f1";
    uint32_t format = 9;
    bool big = true;
    bool big_ids = false;
    bool type_tree = false;  // one type with a nested tree (editor-style metadata)
};

inline void tree_node(std::vector<uint8_t>& o, const std::string& type, const std::string& name, uint32_t children,
                      bool big) {
    o.insert(o.end(), type.begin(), type.end());
    o.push_back(0);
    o.insert(o.end(), name.begin(), name.end());
    o.push_back(0);
    for (int i = 0; i < 5; ++i) put32(o, static_cast<uint32_t>(i == 0 ? 4 : 0), big);
    put32(o, children, big);
}

inline std::vector<uint8_t> file(const std::vector<Object>& objects, const FileOptions& f = {}) {
    std::vector<uint8_t> meta;
    meta.insert(meta.end(), f.version.begin(), f.version.end());
    meta.push_back(0);
    put32(meta, 34, f.big);  // target platform
    if (f.type_tree) {
        put32(meta, 1, f.big);
        put32(meta, 48, f.big);
        tree_node(meta, "Shader", "Base", 2, f.big);
        tree_node(meta, "string", "m_Name", 1, f.big);
        tree_node(meta, "Array", "Array", 0, f.big);
        tree_node(meta, "string", "m_Script", 0, f.big);
    } else {
        put32(meta, 0, f.big);
    }
    put32(meta, f.big_ids ? 1 : 0, f.big);
    put32(meta, static_cast<uint32_t>(objects.size()), f.big);
    uint32_t off = 0;
    std::vector<uint32_t> offsets;
    for (size_t i = 0; i < objects.size(); ++i) {
        offsets.push_back(off);
        if (f.big_ids) {
            put32(meta, 0, f.big);
            put32(meta, static_cast<uint32_t>(i + 1), f.big);
        } else {
            put32(meta, static_cast<uint32_t>(i + 1), f.big);
        }
        put32(meta, off, f.big);
        put32(meta, static_cast<uint32_t>(objects[i].data.size()), f.big);
        put32(meta, objects[i].cls, f.big);
        put16(meta, objects[i].cls, f.big);
        put16(meta, 0, f.big);
        off += static_cast<uint32_t>((objects[i].data.size() + 7) & ~size_t{7});
    }
    put32(meta, 0, f.big);  // externals
    meta.push_back(0);
    const uint32_t data_offset = static_cast<uint32_t>((20 + meta.size() + 15) & ~size_t{15});
    std::vector<uint8_t> o;
    be32(o, static_cast<uint32_t>(meta.size()));
    be32(o, 0);  // file size, patched below
    be32(o, f.format);
    be32(o, data_offset);
    o.push_back(f.big ? 1 : 0);
    o.push_back(0);
    o.push_back(0);
    o.push_back(0);
    o.insert(o.end(), meta.begin(), meta.end());
    o.resize(data_offset, 0);
    for (size_t i = 0; i < objects.size(); ++i) {
        o.resize(data_offset + offsets[i], 0);
        o.insert(o.end(), objects[i].data.begin(), objects[i].data.end());
    }
    const uint32_t size = static_cast<uint32_t>(o.size());
    for (int i = 0; i < 4; ++i) o[4 + i] = static_cast<uint8_t>(size >> (24 - 8 * i));
    return o;
}

}  // namespace unity_fx
