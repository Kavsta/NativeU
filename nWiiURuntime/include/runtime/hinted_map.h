#pragma once
// nxrdiet "maps": a std::map (or a subclass of it) with a direct-mapped last-hit hint in front of find / [] /
// try_emplace. Insertion keeps std::map iterators valid, so only erasing calls drop the hints (one epoch step).
// Hints off (the default): every call is the base's. All erasures must go through this type, not a std::map&.
#include <array>
#include <cstdint>
#include <cstring>
#include <utility>

namespace nwii::runtime {

template <class Base, unsigned Slots = 512>
class HintedMap : public Base {
    static_assert((Slots & (Slots - 1)) == 0);

public:
    using key_type = typename Base::key_type;
    using mapped_type = typename Base::mapped_type;
    using iterator = typename Base::iterator;
    using const_iterator = typename Base::const_iterator;
    using Base::Base;
    HintedMap& operator=(const HintedMap&) = delete;

    void set_hints(bool on) {
        on_ = on;
        ++epoch_;
    }
    iterator find(const key_type& key) {
        if (!on_) return Base::find(key);
        Hint& h = hints_[slot(key)];
        if (h.epoch == epoch_ && h.it->first == key) {
            ++hits_;
            return h.it;
        }
        const iterator it = Base::find(key);
        if (it != Base::end()) h = {epoch_, it};
        return it;
    }
    const_iterator find(const key_type& key) const { return Base::find(key); }
    bool contains(const key_type& key) { return find(key) != Base::end(); }
    size_t count(const key_type& key) { return contains(key) ? 1 : 0; }
    mapped_type& operator[](const key_type& key) {
        if (on_) {
            const iterator it = find(key);
            if (it != Base::end()) return it->second;
        }
        return Base::operator[](key);
    }
    template <class... A>
    std::pair<iterator, bool> try_emplace(const key_type& key, A&&... a) {
        if (on_) {
            const iterator it = find(key);
            if (it != Base::end()) return {it, false};
        }
        return Base::try_emplace(key, std::forward<A>(a)...);
    }
    template <class A>
    auto erase(A&& a) {
        ++epoch_;
        return Base::erase(std::forward<A>(a));
    }
    iterator erase(const_iterator first, const_iterator last) {
        ++epoch_;
        return Base::erase(first, last);
    }
    void clear() {
        ++epoch_;
        Base::clear();
    }
    template <class... A>
    auto extract(A&&... a) {
        ++epoch_;
        return Base::extract(std::forward<A>(a)...);
    }
    void swap(HintedMap& o) {
        ++epoch_;
        ++o.epoch_;
        Base::swap(o);
    }
    // std::erase_if binds to the std::map base and would skip the epoch.
    template <class Pred>
    friend size_t erase_if(HintedMap& m, Pred pred) {
        size_t n = 0;
        for (iterator it = m.Base::begin(); it != m.Base::end();) {
            if (pred(*it)) {
                it = m.erase(const_iterator(it));
                ++n;
            } else {
                ++it;
            }
        }
        return n;
    }
    uint64_t hint_hits() const { return hits_; }

private:
    struct Hint {
        uint64_t epoch{0};
        iterator it{};
    };
    // Keys are word structs without padding (padding could only cost a miss: the match is by operator==).
    static unsigned slot(const key_type& key) {
        uint32_t w[sizeof(key_type) / 4];
        std::memcpy(w, &key, sizeof w);
        uint32_t h = 2166136261u;
        for (const uint32_t x : w) h = (h ^ x) * 16777619u;
        return (h ^ (h >> 15)) & (Slots - 1);
    }
    std::array<Hint, Slots> hints_{};
    uint64_t epoch_{1}, hits_{0};
    bool on_{false};
};

}  // namespace nwii::runtime
