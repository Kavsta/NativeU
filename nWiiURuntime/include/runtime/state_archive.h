#pragma once

// nustate (2026-12-21): one binary archive for save states. The same code path
// writes and reads: every object lists its fields once in a
// `template <class A> void state_io(A& ar)` member (NWII_STATE_FIELDS below) or
// a `void state_io(state::Archive&)` member, and `Archive::io` walks them.
// Trivially copyable types without a state_io member are copied as raw bytes
// (a state only loads into the build that wrote it, see savestate.h, so the
// layout is identical); containers, strings, optionals and smart pointers are
// walked element by element. Raw pointers are refused at compile time: host
// pointers never go into a state.
//
// nustate2 (2026-12-23): schema walk. `Archive(Archive::SchemaTag{})` writes no
// bytes: the same state_io code is walked once per TYPE (containers, optionals
// and pointers through one default-constructed element, never their contents)
// and every field's wire kind and size is mixed into schema_hash(). Two builds
// with the same hash read each other's payloads; a struct that grew, a field
// list that changed order or a new section gives another hash. A custom
// state_io must stay data independent and free of side effects when
// ar.schema() is true (saving() and loading() are both false then).

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <cstdio>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace nwii::runtime::state {

struct StateError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

template <class T, template <class...> class Tmpl>
inline constexpr bool is_spec_v = false;
template <template <class...> class Tmpl, class... A>
inline constexpr bool is_spec_v<Tmpl<A...>, Tmpl> = true;

template <class T>
inline constexpr bool is_std_array_v = false;
template <class T, size_t N>
inline constexpr bool is_std_array_v<std::array<T, N>> = true;

template <class T>
inline constexpr bool is_atomic_v = false;
template <class T>
inline constexpr bool is_atomic_v<std::atomic<T>> = true;

template <class T>
concept RawCopyable = std::is_trivially_copyable_v<T> && !std::is_pointer_v<T> &&
                      !std::is_member_pointer_v<T> && !is_atomic_v<T>;

// Type name for the schema trace (diagnostics only, never hashed: compilers spell it differently).
template <class T>
constexpr std::string_view type_name() {
#if defined(__clang__) || defined(__GNUC__)
    std::string_view p = __PRETTY_FUNCTION__;
    const auto at = p.find("T = ");
    if (at == std::string_view::npos) return "?";
    p.remove_prefix(at + 4);
    const auto end = p.find_first_of(";]");
    return end == std::string_view::npos ? p : p.substr(0, end);
#else
    return "?";
#endif
}

class Archive {
public:
    // Writer.
    Archive() = default;
    // Reader over `bytes` (owned).
    explicit Archive(std::vector<uint8_t> bytes) : buf_(std::move(bytes)), loading_(true) {}
    // Schema walker (see the header comment). `trace`: optional readable form, one line per field.
    struct SchemaTag {};
    explicit Archive(SchemaTag, std::string* trace = nullptr) : schema_(true), trace_(trace) {}

    bool loading() const { return loading_; }
    bool saving() const { return !loading_ && !schema_; }
    bool schema() const { return schema_; }
    uint64_t schema_hash() const { return hash_; }
    // Format version of the payload being read (savestate.h kFormatVersion when writing): state_io
    // code reads fields a newer format added only `if (ar.version() >= N)`.
    uint32_t version() const { return version_; }
    void set_version(uint32_t v) { version_ = v; }
    // Reader whose buffer starts AFTER the guest-memory section: that section was restored straight
    // from the file stream (savestate.h NWIIU_STATE_STREAM), never held in memory.
    bool memory_streamed() const { return memory_streamed_; }
    void set_memory_streamed(bool on) { memory_streamed_ = on; }
    // Schema walk: a fixed marker for hand-written wire layouts (e.g. the page records of guest memory).
    void schema_note(std::string_view what, uint64_t n = 0, std::string_view type = {}) {
        if (!schema_) return;
        for (const char c : what) mix(static_cast<uint8_t>(c));
        mix(0x100 + n);
        if (trace_ != nullptr) {
            trace_->append(depth_ * 2, ' ');
            trace_->append(what);
            if (n != 0) trace_->append(" " + std::to_string(n));
            if (!type.empty()) {
                trace_->append("  ");
                trace_->append(type);
            }
            trace_->push_back('\n');
        }
    }
    std::vector<uint8_t>& buffer() { return buf_; }
    const std::vector<uint8_t>& buffer() const { return buf_; }
    size_t position() const { return pos_; }
    bool at_end() const { return pos_ == buf_.size(); }

    void bytes(void* data, size_t n) {
        if (schema_) {
            schema_note("bytes", n);
            return;
        }
        if (n == 0) return;
        if (loading_) {
            if (n > buf_.size() - pos_) throw StateError("state archive truncated");
            std::memcpy(data, buf_.data() + pos_, n);
            pos_ += n;
        } else {
            const auto* p = static_cast<const uint8_t*>(data);
            buf_.insert(buf_.end(), p, p + n);
        }
    }

    // Reader: step over n bytes (they stay readable through buffer()).
    void skip(size_t n) {
        if (n > buf_.size() - pos_) throw StateError("state archive truncated");
        pos_ += n;
    }

    // Element count of a container (written / read, bounded by the bytes left
    // so a corrupt count cannot ask for terabytes).
    uint64_t count(uint64_t n) {
        if (schema_) {
            schema_note("count");
            return n;
        }
        io_raw(n);
        // Every element takes at least one byte in the archive.
        if (loading_ && n > buf_.size() - pos_)
            throw StateError("state archive: implausible element count");
        return n;
    }

    // A named section marker: a reader stops with a clear error when the
    // writer's sections were different (another build, a corrupt file).
    void section(std::string_view name) {
        if (schema_) {
            schema_note("section");
            schema_note(name);
            return;
        }
        std::string tag(name);
        io(tag);
        if (loading_ && tag != name)
            throw StateError("state archive: expected section '" + std::string(name) +
                             "', found '" + tag.substr(0, 40) + "'");
    }

    template <class... T>
    void fields(T&... values) {
        (io(values), ...);
    }
    // NWII_STATE_FIELDS: as fields(); the schema walk also mixes the field names (a reorder of two
    // fields of one type changes the hash).
    template <class... T>
    void fields_named(const char* names, T&... values) {
        if (schema_) schema_note(names);
        (io(values), ...);
    }

    template <class T>
    void io(T& v) {
        using U = std::remove_cv_t<T>;
        if (schema_) [[unlikely]] {
            schema_io(const_cast<U&>(v));
            return;
        }
        if constexpr (requires(U& u, Archive& a) { u.state_io(a); }) {
            v.state_io(*this);
        } else if constexpr (requires(U& u, Archive& a) { state_io(a, u); }) {
            // A free state_io(Archive&, T&) found by ADL (types whose header
            // must not change, e.g. the generated-shard closure).
            state_io(*this, v);
        } else if constexpr (std::is_same_v<U, std::string>) {
            uint64_t n = count(v.size());
            if (loading_) {
                if (n > buf_.size() - pos_) throw StateError("state archive truncated");
                v.assign(reinterpret_cast<const char*>(buf_.data() + pos_), n);
                pos_ += n;
            } else {
                bytes(v.data(), n);
            }
        } else if constexpr (std::is_same_v<U, std::filesystem::path>) {
            std::string s = v.generic_string();
            io(s);
            if (loading_) v = std::filesystem::path(s);
        } else if constexpr (is_atomic_v<U>) {
            auto value = v.load(std::memory_order_relaxed);
            io(value);
            if (loading_) v.store(value, std::memory_order_relaxed);
        } else if constexpr (is_spec_v<U, std::vector>) {
            io_vector(v);
        } else if constexpr (is_spec_v<U, std::deque>) {
            uint64_t n = count(v.size());
            if (loading_) {
                v.clear();
                v.resize(n);
            }
            for (auto& e : v) io(e);
        } else if constexpr (is_std_array_v<U>) {
            using E = typename U::value_type;
            if constexpr (RawCopyable<E>) {
                bytes(v.data(), sizeof(E) * v.size());
            } else {
                for (auto& e : v) io(e);
            }
        } else if constexpr (is_spec_v<U, std::map> || is_spec_v<U, std::multimap> ||
                             is_spec_v<U, std::unordered_map>) {
            using K = typename U::key_type;
            using M = typename U::mapped_type;
            uint64_t n = count(v.size());
            if (loading_) {
                v.clear();
                for (uint64_t i = 0; i < n; ++i) {
                    K key{};
                    io(key);
                    M mapped{};
                    io(mapped);
                    v.emplace(std::move(key), std::move(mapped));
                }
            } else {
                for (auto& [key, mapped] : v) {
                    K k = key;
                    io(k);
                    io(mapped);
                }
            }
        } else if constexpr (is_spec_v<U, std::set> || is_spec_v<U, std::multiset> ||
                             is_spec_v<U, std::unordered_set>) {
            using K = typename U::key_type;
            uint64_t n = count(v.size());
            if (loading_) {
                v.clear();
                for (uint64_t i = 0; i < n; ++i) {
                    K key{};
                    io(key);
                    v.insert(std::move(key));
                }
            } else {
                for (const auto& key : v) {
                    K k = key;
                    io(k);
                }
            }
        } else if constexpr (is_spec_v<U, std::optional>) {
            uint8_t has = v.has_value();
            io_raw(has);
            if (loading_) {
                if (has) {
                    v.emplace();
                    io(*v);
                } else {
                    v.reset();
                }
            } else if (has) {
                io(*v);
            }
        } else if constexpr (is_spec_v<U, std::pair>) {
            io(v.first);
            io(v.second);
        } else if constexpr (is_spec_v<U, std::tuple>) {
            std::apply([this](auto&... e) { (io(e), ...); }, v);
        } else if constexpr (is_spec_v<U, std::unique_ptr> || is_spec_v<U, std::shared_ptr>) {
            using E = typename U::element_type;
            static_assert(!std::is_void_v<E>, "state archive: opaque pointer");
            uint8_t has = v != nullptr;
            io_raw(has);
            if (loading_) {
                if (!has) {
                    v.reset();
                } else {
                    if constexpr (is_spec_v<U, std::unique_ptr>) v = std::make_unique<E>();
                    else v = std::make_shared<E>();
                    io(*v);
                }
            } else if (has) {
                io(*v);
            }
        } else if constexpr (RawCopyable<U>) {
            io_raw(v);
        } else {
            static_assert(sizeof(U) == 0,
                          "state archive: type needs a state_io member (or is a host pointer)");
        }
    }

private:
    void mix(uint64_t v) {
        hash_ = (hash_ ^ v) * 0x100000001b3ull;
        hash_ ^= hash_ >> 29;
    }
    template <class T>
    struct TypeId {
        static inline const char id{};
    };
    // One level of the schema walk for type U; false = U is already being walked (a type that
    // holds itself through a container): noted, not entered again.
    template <class U>
    bool schema_enter(std::string_view kind, uint64_t n = 0) {
        const void* id = &TypeId<U>::id;
        for (const void* open : open_types_)
            if (open == id) {
                schema_note("recursive");
                return false;
            }
        for (const char c : kind) mix(static_cast<uint8_t>(c));
        mix(0x200 + n);
        if (trace_ != nullptr) {
            trace_->append(depth_ * 2, ' ');
            trace_->append(kind);
            if (n != 0) trace_->append(" " + std::to_string(n));
            trace_->append("  ");
            trace_->append(type_name<U>());
            trace_->push_back('\n');
        }
        open_types_.push_back(id);
        ++depth_;
        return true;
    }
    void schema_leave() {
        open_types_.pop_back();
        --depth_;
        mix(0x2FF);
    }
    // A default-constructed element stands for a container's contents.
    template <class E>
    void schema_element() {
        auto e = std::make_unique<E>();
        schema_io(*e);
    }
    template <class U>
    void schema_io(U& v) {
        if constexpr (requires(U& u, Archive& a) { u.state_io(a); }) {
            if (!schema_enter<U>("struct")) return;
            v.state_io(*this);
            schema_leave();
        } else if constexpr (requires(U& u, Archive& a) { state_io(a, u); }) {
            if (!schema_enter<U>("struct")) return;
            state_io(*this, v);
            schema_leave();
        } else if constexpr (std::is_same_v<U, std::string> ||
                             std::is_same_v<U, std::filesystem::path>) {
            schema_note("string");
        } else if constexpr (is_atomic_v<U>) {
            schema_note("raw", sizeof(v.load()), type_name<U>());
        } else if constexpr (is_spec_v<U, std::vector>) {
            using E = typename U::value_type;
            if constexpr (std::is_same_v<E, bool>) {
                schema_note("vector<bool>");
            } else if constexpr (RawCopyable<E>) {
                schema_note("vector<raw>", sizeof(E), type_name<E>());
            } else {
                if (!schema_enter<U>("vector")) return;
                schema_element<E>();
                schema_leave();
            }
        } else if constexpr (is_spec_v<U, std::deque>) {
            if (!schema_enter<U>("deque")) return;
            schema_element<typename U::value_type>();
            schema_leave();
        } else if constexpr (is_std_array_v<U>) {
            using E = typename U::value_type;
            if constexpr (RawCopyable<E>) {
                schema_note("array<raw>", sizeof(E) * v.size(), type_name<U>());
            } else {
                if (!schema_enter<U>("array", v.size())) return;
                if (v.size() != 0) schema_io(v[0]);
                schema_leave();
            }
        } else if constexpr (is_spec_v<U, std::map> || is_spec_v<U, std::multimap> ||
                             is_spec_v<U, std::unordered_map>) {
            if (!schema_enter<U>("map")) return;
            schema_element<typename U::key_type>();
            schema_element<typename U::mapped_type>();
            schema_leave();
        } else if constexpr (is_spec_v<U, std::set> || is_spec_v<U, std::multiset> ||
                             is_spec_v<U, std::unordered_set>) {
            if (!schema_enter<U>("set")) return;
            schema_element<typename U::key_type>();
            schema_leave();
        } else if constexpr (is_spec_v<U, std::optional>) {
            if (!schema_enter<U>("optional")) return;
            schema_element<typename U::value_type>();
            schema_leave();
        } else if constexpr (is_spec_v<U, std::pair>) {
            if (!schema_enter<U>("pair")) return;
            schema_io(const_cast<std::remove_cv_t<typename U::first_type>&>(v.first));
            schema_io(const_cast<std::remove_cv_t<typename U::second_type>&>(v.second));
            schema_leave();
        } else if constexpr (is_spec_v<U, std::tuple>) {
            if (!schema_enter<U>("tuple")) return;
            std::apply([this](auto&... e) { (schema_io(e), ...); }, v);
            schema_leave();
        } else if constexpr (is_spec_v<U, std::unique_ptr> || is_spec_v<U, std::shared_ptr>) {
            using E = typename U::element_type;
            static_assert(!std::is_void_v<E>, "state archive: opaque pointer");
            if (!schema_enter<U>("pointer")) return;
            schema_element<E>();
            schema_leave();
        } else if constexpr (RawCopyable<U>) {
            schema_note("raw", sizeof(U), type_name<U>());
        } else {
            static_assert(sizeof(U) == 0,
                          "state archive: type needs a state_io member (or is a host pointer)");
        }
    }

    template <class T>
    void io_raw(T& v) {
        bytes(&v, sizeof v);
    }
    template <class V>
    void io_vector(V& v) {
        using E = typename V::value_type;
        uint64_t n = count(v.size());
        if constexpr (std::is_same_v<E, bool>) {
            if (loading_) v.assign(n, false);
            for (uint64_t i = 0; i < n; ++i) {
                uint8_t b = v[i];
                io_raw(b);
                if (loading_) v[i] = b != 0;
            }
        } else if constexpr (RawCopyable<E>) {
            if (loading_) {
                if (n > (buf_.size() - pos_) / (sizeof(E) ? sizeof(E) : 1))
                    throw StateError("state archive truncated");
                v.resize(n);
            }
            bytes(v.data(), sizeof(E) * n);
        } else {
            if (loading_) {
                v.clear();
                v.resize(n);
            }
            for (auto& e : v) io(e);
        }
    }

    std::vector<uint8_t> buf_;
    size_t pos_{};
    bool loading_{};
    bool schema_{};
    bool memory_streamed_{};
    uint32_t version_{~uint32_t{0}};  // "current" until a reader sets the file's version
    uint64_t hash_{0xcbf29ce484222325ull};
    uint32_t depth_{};
    std::string* trace_{};
    std::vector<const void*> open_types_;
};

} // namespace nwii::runtime::state

// Field list of a struct, next to its definition:
//   struct MutexState { uint32_t owner{}; std::vector<Waiter> waiters;
//                       NWII_STATE_FIELDS(owner, waiters) };
// A template member keeps the struct an aggregate and needs no include of this
// header where the struct is defined.
#define NWII_STATE_FIELDS(...)            \
    template <class NwiiStateAr>          \
    void state_io(NwiiStateAr& nwii_ar) { \
        nwii_ar.fields_named(#__VA_ARGS__, __VA_ARGS__); \
    }
