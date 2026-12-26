#pragma once

#include "runtime/cpu_context.h"
#include "runtime/memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cmath>
#include <cstdint>

namespace nwii::runtime::cafe_input {

struct Vector3 {
    float x{};
    float y{};
    float z{};

    bool operator==(const Vector3&) const = default;
};

// KPADMPDir and VPADDir are three consecutive SDK Vec values (X, Y, Z),
// each containing three big-endian f32 components.
struct Direction {
    std::array<Vector3, 3> axes{{{1.0F, 0.0F, 0.0F},
                                 {0.0F, 1.0F, 0.0F},
                                 {0.0F, 0.0F, 1.0F}}};

    bool operator==(const Direction&) const = default;
};

inline constexpr uint32_t kDirectionSize = 9 * sizeof(float);
inline constexpr Direction kDefaultDirection{};

struct FilterParameters {
    float play_radius{};
    float sensitivity{1.0F};

    bool operator==(const FilterParameters&) const = default;
};

struct KpadMotionSettings {
    // KPAD_MPLS_ZERODRIFT_STANDARD.
    uint32_t zero_drift_mode{1};
    Direction direction{};
    Direction direction_base{};
    bool direction_revision_enabled{};
    float direction_revision_weight{};
    bool dpd_revision_enabled{};
    float dpd_revision_weight{};

    bool operator==(const KpadMotionSettings&) const = default;
};

struct KpadInputSettings {
    FilterParameters position_filter{};
    KpadMotionSettings motionplus{};

    bool operator==(const KpadInputSettings&) const = default;
};

// Keep these separate from the raw PadscoreState used in v1-v5 archives.
struct KpadParameters {
    FilterParameters acceleration_filter{};
    FilterParameters distance_filter{};
    FilterParameters horizontal_filter{};
    std::array<float, 2> button_repeat{};
};

struct VpadParameters {
    FilterParameters acceleration_filter{};
    std::array<float, 2> button_repeat{};
};

struct VpadGyroSettings {
    // VPAD_GYRO_ZERODRIFT_STANDARD.
    uint32_t zero_drift_mode{1};
    Direction direction{};
    Direction direction_base{};
    bool direction_revision_enabled{};
    float direction_revision_weight{};

    bool operator==(const VpadGyroSettings&) const = default;
};

// Cafe single-precision arguments arrive in FPR slots. The interpreter keeps
// the guest FPR value as a double lane, matching existing HLE adapters.
inline float fpr_f32(const CPUContext& cpu, size_t fpr_index) {
    return static_cast<float>(std::bit_cast<double>(cpu.fpr.at(fpr_index)[0]));
}

inline Direction read_direction(const GuestMemory& memory, uint32_t address,
                                uint32_t pc) {
    memory.validate_range(address, kDirectionSize, pc, MemoryAccess::read);
    Direction direction;
    for (size_t axis = 0; axis < direction.axes.size(); ++axis) {
        std::array<float, 3> values{};
        for (size_t component = 0; component < values.size(); ++component) {
            const uint32_t offset = static_cast<uint32_t>(
                (axis * values.size() + component) * sizeof(float));
            values[component] = std::bit_cast<float>(memory.read32(address + offset, pc));
        }
        direction.axes[axis] = {values[0], values[1], values[2]};
    }
    return direction;
}

inline void write_direction(GuestMemory& memory, uint32_t address,
                            const Direction& direction, uint32_t pc) {
    memory.validate_range(address, kDirectionSize, pc, MemoryAccess::write);
    for (size_t axis = 0; axis < direction.axes.size(); ++axis) {
        const auto& value = direction.axes[axis];
        const float components[] = {value.x, value.y, value.z};
        for (size_t component = 0; component < 3; ++component) {
            const uint32_t offset = static_cast<uint32_t>(
                (axis * 3 + component) * sizeof(float));
            memory.write32(address + offset,
                           std::bit_cast<uint32_t>(components[component]), pc);
        }
    }
}


namespace detail {

struct Quaternion {
    double x{};
    double y{};
    double z{};
    double w{1.0};
};

inline bool valid_rotation(const Direction& direction) {
    const auto& x = direction.axes[0];
    const auto& y = direction.axes[1];
    const auto& z = direction.axes[2];
    const auto finite = [](const Vector3& axis) {
        return std::isfinite(axis.x) && std::isfinite(axis.y) &&
               std::isfinite(axis.z);
    };
    if (!finite(x) || !finite(y) || !finite(z)) {
        return false;
    }
    const auto dot = [](const Vector3& a, const Vector3& b) {
        return static_cast<double>(a.x) * b.x +
               static_cast<double>(a.y) * b.y +
               static_cast<double>(a.z) * b.z;
    };
    constexpr double tolerance = 1.0e-3;
    const double determinant =
        static_cast<double>(x.x) * (static_cast<double>(y.y) * z.z -
                                    static_cast<double>(y.z) * z.y) -
        static_cast<double>(y.x) * (static_cast<double>(x.y) * z.z -
                                    static_cast<double>(x.z) * z.y) +
        static_cast<double>(z.x) * (static_cast<double>(x.y) * y.z -
                                    static_cast<double>(x.z) * y.y);
    return std::abs(dot(x, x) - 1.0) <= tolerance &&
           std::abs(dot(y, y) - 1.0) <= tolerance &&
           std::abs(dot(z, z) - 1.0) <= tolerance &&
           std::abs(dot(x, y)) <= tolerance &&
           std::abs(dot(x, z)) <= tolerance &&
           std::abs(dot(y, z)) <= tolerance &&
           std::abs(determinant - 1.0) <= tolerance;
}

inline Quaternion to_quaternion(const Direction& direction) {
    // The three Cafe vectors are the columns of the rotation matrix.
    const double m00 = direction.axes[0].x;
    const double m01 = direction.axes[1].x;
    const double m02 = direction.axes[2].x;
    const double m10 = direction.axes[0].y;
    const double m11 = direction.axes[1].y;
    const double m12 = direction.axes[2].y;
    const double m20 = direction.axes[0].z;
    const double m21 = direction.axes[1].z;
    const double m22 = direction.axes[2].z;
    Quaternion q;
    const double trace = m00 + m11 + m22;
    if (trace > 0.0) {
        const double scale = std::sqrt(trace + 1.0) * 2.0;
        q.w = 0.25 * scale;
        q.x = (m21 - m12) / scale;
        q.y = (m02 - m20) / scale;
        q.z = (m10 - m01) / scale;
    } else if (m00 > m11 && m00 > m22) {
        const double scale = std::sqrt(1.0 + m00 - m11 - m22) * 2.0;
        q.w = (m21 - m12) / scale;
        q.x = 0.25 * scale;
        q.y = (m01 + m10) / scale;
        q.z = (m02 + m20) / scale;
    } else if (m11 > m22) {
        const double scale = std::sqrt(1.0 + m11 - m00 - m22) * 2.0;
        q.w = (m02 - m20) / scale;
        q.x = (m01 + m10) / scale;
        q.y = 0.25 * scale;
        q.z = (m12 + m21) / scale;
    } else {
        const double scale = std::sqrt(1.0 + m22 - m00 - m11) * 2.0;
        q.w = (m10 - m01) / scale;
        q.x = (m02 + m20) / scale;
        q.y = (m12 + m21) / scale;
        q.z = 0.25 * scale;
    }
    return q;
}

inline Quaternion normalized(Quaternion q) {
    const double length = std::sqrt(q.x * q.x + q.y * q.y +
                                    q.z * q.z + q.w * q.w);
    q.x /= length;
    q.y /= length;
    q.z /= length;
    q.w /= length;
    return q;
}

inline Direction from_quaternion(Quaternion q) {
    q = normalized(q);
    const double xx = q.x * q.x;
    const double yy = q.y * q.y;
    const double zz = q.z * q.z;
    const double xy = q.x * q.y;
    const double xz = q.x * q.z;
    const double yz = q.y * q.z;
    const double wx = q.w * q.x;
    const double wy = q.w * q.y;
    const double wz = q.w * q.z;
    Direction direction;
    direction.axes[0] = {
        static_cast<float>(1.0 - 2.0 * (yy + zz)),
        static_cast<float>(2.0 * (xy + wz)),
        static_cast<float>(2.0 * (xz - wy)),
    };
    direction.axes[1] = {
        static_cast<float>(2.0 * (xy - wz)),
        static_cast<float>(1.0 - 2.0 * (xx + zz)),
        static_cast<float>(2.0 * (yz + wx)),
    };
    direction.axes[2] = {
        static_cast<float>(2.0 * (xz + wy)),
        static_cast<float>(2.0 * (yz - wx)),
        static_cast<float>(1.0 - 2.0 * (xx + yy)),
    };
    return direction;
}

}  // namespace detail

inline Direction blend(const Direction& current, const Direction& base,
                       float weight) {
    // The SDK documents a 0..1 weight. Invalid directions are opaque values:
    // keep the current basis rather than inventing an orientation or blending
    // toward a degenerate matrix.
    if (!(weight >= 0.0F)) {
        weight = 0.0F;
    } else if (weight > 1.0F) {
        weight = 1.0F;
    }
    if (!detail::valid_rotation(current) || !detail::valid_rotation(base)) {
        return current;
    }
    if (weight == 0.0F) {
        return current;
    }
    if (weight == 1.0F) {
        return base;
    }

    auto from = detail::to_quaternion(current);
    auto to = detail::to_quaternion(base);
    double cosine = from.x * to.x + from.y * to.y + from.z * to.z +
                    from.w * to.w;
    // q and -q encode the same rotation; choose the shorter arc.
    if (cosine < 0.0) {
        to.x = -to.x;
        to.y = -to.y;
        to.z = -to.z;
        to.w = -to.w;
        cosine = -cosine;
    }
    cosine = std::clamp(cosine, 0.0, 1.0);

    const double t = weight;
    detail::Quaternion result;
    if (cosine > 0.9995) {
        result = {
            from.x + (to.x - from.x) * t,
            from.y + (to.y - from.y) * t,
            from.z + (to.z - from.z) * t,
            from.w + (to.w - from.w) * t,
        };
    } else {
        const double theta = std::acos(cosine);
        const double sine = std::sin(theta);
        const double from_weight = std::sin((1.0 - t) * theta) / sine;
        const double to_weight = std::sin(t * theta) / sine;
        result = {
            from.x * from_weight + to.x * to_weight,
            from.y * from_weight + to.y * to_weight,
            from.z * from_weight + to.z * to_weight,
            from.w * from_weight + to.w * to_weight,
        };
    }
    return detail::from_quaternion(result);
}

}  // namespace nwii::runtime::cafe_input
