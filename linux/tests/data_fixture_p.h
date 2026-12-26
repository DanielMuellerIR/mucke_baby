#pragma once

#include "../src/types.h"

namespace Mucke::DataTest {
#ifdef Q_OS_WIN
inline constexpr auto localFormat = "mucke-baby-windows-library";
#else
inline constexpr auto localFormat = "mucke-baby-linux-library";
#endif

inline Json emptyLibrary(int version = 1) {
    return {{"format", localFormat}, {"formatVersion", version}, {"stations", Json::array()},
            {"groups", Json::array()}, {"bookmarks", Json::array()}};
}
} // namespace Mucke::DataTest
