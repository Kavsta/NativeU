// nxL1B: the same ordering as std::less for the composite map keys of the
// render path, compared word by word inline. libstdc++ emits
// operator<=>(std::array) / (std::pair) / (std::tuple) out of line with one
// more call per element (-Os, hw40 profile: 6.5-8 ms/frame in key compares).
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <tuple>
#include <utility>

namespace nwii::runtime {

// <0, 0, >0 like a <=> b.
template <class T>
[[gnu::always_inline]] inline int key_compare(const T& a, const T& b) {
    const std::less<T> less;
    return less(a, b) ? -1 : less(b, a) ? 1 : 0;
}

// Declared first: the composite overloads call each other.
template <class T, std::size_t N>
[[gnu::always_inline]] inline int key_compare(const std::array<T, N>& a,
                                              const std::array<T, N>& b);
template <class A, class B>
[[gnu::always_inline]] inline int key_compare(const std::pair<A, B>& a,
                                              const std::pair<A, B>& b);
template <class... T>
[[gnu::always_inline]] inline int key_compare(const std::tuple<T...>& a,
                                              const std::tuple<T...>& b);

template <class T, std::size_t N>
inline int key_compare(const std::array<T, N>& a, const std::array<T, N>& b) {
    for (std::size_t i = 0; i < N; ++i) {
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

template <class A, class B>
inline int key_compare(const std::pair<A, B>& a, const std::pair<A, B>& b) {
    const int first = key_compare(a.first, b.first);
    return first != 0 ? first : key_compare(a.second, b.second);
}

template <class... T>
inline int key_compare(const std::tuple<T...>& a, const std::tuple<T...>& b) {
    return [&]<std::size_t... I>(std::index_sequence<I...>) {
        int result = 0;
        (void)(((result = key_compare(std::get<I>(a), std::get<I>(b))) != 0) || ...);
        return result;
    }(std::index_sequence_for<T...>{});
}

// Drop-in Compare argument for std::map / std::set.
struct KeyLess {
    template <class K>
    [[gnu::always_inline]] bool operator()(const K& a, const K& b) const {
        return key_compare(a, b) < 0;
    }
};

}  // namespace nwii::runtime
