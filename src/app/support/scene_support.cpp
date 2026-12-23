#include "app/support/scene_support.h"

#include "app/app_constants.h"

#include <windows.h>

#include <algorithm>
#include <cmath>

namespace gw::app_support {

int RingPixels(unsigned dpi) {
    const float scale = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
    return std::max(6, static_cast<int>(std::lround(10.0f * scale)));
}

bool UsesSceneSample(ThemeKind kind) {
    return kind == ThemeKind::Adaptive || kind == ThemeKind::Reflection;
}

bool SystemInputIdle(uint64_t now_ms) {
    LASTINPUTINFO info{};
    info.cbSize = sizeof(info);
    if (GetLastInputInfo(&info) == FALSE) {
        return false;
    }
    const uint32_t now32 = static_cast<uint32_t>(now_ms);
    return static_cast<uint32_t>(now32 - info.dwTime) >= kSceneIdleInputMs;
}

}  // namespace gw::app_support
