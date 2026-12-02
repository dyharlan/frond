/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <functional>
#include <string>

#include <fmt/format.h>
#include <mcl/stdint.hpp>

namespace Dynarmic::IR {

class LocationDescriptor {
public:
    explicit LocationDescriptor(u64 value)
            : value(value) {}

    bool operator==(const LocationDescriptor& o) const {
        return value == o.Value();
    }

    bool operator!=(const LocationDescriptor& o) const {
        return !operator==(o);
    }

    u64 Value() const { return value; }

private:
    u64 value;
};

std::string ToString(const LocationDescriptor& descriptor);

inline bool operator<(const LocationDescriptor& x, const LocationDescriptor& y) noexcept {
    return x.Value() < y.Value();
}

}  // namespace Dynarmic::IR

namespace Dynarmic::IR {
/// Frond: a block lookup hash chosen when the JIT is made: the raw key (std::hash) or a mix of all its bits.
struct BlockKeyHash {
    bool mixed = false;
    size_t operator()(const LocationDescriptor& x) const noexcept {
        if (!mixed)
            return std::hash<u64>()(x.Value());
        const u64 h = (x.Value() ^ (x.Value() >> 32)) * 0x9E3779B97F4A7C15ull;
        return static_cast<size_t>(h ^ (h >> 32));
    }
};
}  // namespace Dynarmic::IR

namespace std {
template<>
struct less<Dynarmic::IR::LocationDescriptor> {
    bool operator()(const Dynarmic::IR::LocationDescriptor& x, const Dynarmic::IR::LocationDescriptor& y) const noexcept {
        return x < y;
    }
};
template<>
struct hash<Dynarmic::IR::LocationDescriptor> {
    size_t operator()(const Dynarmic::IR::LocationDescriptor& x) const noexcept {
        return std::hash<u64>()(x.Value());
    }
};
}  // namespace std

template<>
struct fmt::formatter<Dynarmic::IR::LocationDescriptor> : fmt::formatter<std::string> {
    template<typename FormatContext>
    auto format(Dynarmic::IR::LocationDescriptor descriptor, FormatContext& ctx) const {
        return formatter<std::string>::format(ToString(descriptor), ctx);
    }
};
