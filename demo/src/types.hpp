#pragma once

#include <intsh>
#include <limits>
#include <type_traits>

// Shared demo types.
#include <pnes/video.hpp>

using namespace br0::intsh;

namespace demo {

    constexpr u8 viewport_mx() { return video::viewport_tx() >> 1; }
    constexpr u8 viewport_my() { return video::viewport_ty() >> 1; }

    constexpr oam::oam_t ParkedSpriteY() {
#ifdef TARGET_NES
        return 0xf0;
#else
        return video::viewport_py();
#endif
    }

template <typename int_type, auto number>
class Framerated {
    static_assert(std::is_arithmetic_v<int_type>,
        "Framerated: int_type must be an arithmetic type");
    static_assert(std::is_convertible_v<decltype(number), int_type>,
        "Framerated: number must be (weakly) convertible to int_type");

    static constexpr long double raw        = static_cast<long double>(number);
    static constexpr long double scaledUp   = raw * 1.2L;
    static constexpr long double scaledDown = raw * (5.0L / 6.0L);
    static constexpr long double scaledAccel = raw * 1.44L;   // speed change per frame: 1.2 twice

    static_assert(raw >= static_cast<long double>(std::numeric_limits<int_type>::lowest()) &&
                  raw <= static_cast<long double>(std::numeric_limits<int_type>::max()),
        "Framerated: number does not fit in int_type");
    static_assert(scaledUp >= static_cast<long double>(std::numeric_limits<int_type>::lowest()) &&
                  scaledUp <= static_cast<long double>(std::numeric_limits<int_type>::max()),
        "Framerated: number * 1.2 (50Hz scale-up) overflows/underflows int_type");
    static_assert(scaledDown >= static_cast<long double>(std::numeric_limits<int_type>::lowest()) &&
                  scaledDown <= static_cast<long double>(std::numeric_limits<int_type>::max()),
        "Framerated: number * 5/6 (50Hz scale-down) overflows/underflows int_type");
    static_assert(scaledAccel >= static_cast<long double>(std::numeric_limits<int_type>::lowest()) &&
                  scaledAccel <= static_cast<long double>(std::numeric_limits<int_type>::max()),
        "Framerated: number * 1.44 (50Hz accel scale) overflows/underflows int_type");

    static constexpr int_type up[2] = {
        static_cast<int_type>(raw), static_cast<int_type>(scaledUp)
    };
    static constexpr int_type down[2] = {
        static_cast<int_type>(raw), static_cast<int_type>(scaledDown)
    };
    static constexpr int_type accel[2] = {
        static_cast<int_type>(raw), static_cast<int_type>(scaledAccel)
    };

public:
    static int_type ScaleUp()   { return up[::video::Is50Hz()]; }
    static int_type ScaleDown() { return down[::video::Is50Hz()]; }
    static int_type ScaleAccel() { return accel[::video::Is50Hz()]; }
};

}
