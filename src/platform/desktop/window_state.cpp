#include "platform/desktop/window_state.h"

#include <dwmapi.h>

namespace gw {

bool IsWindowCloaked(HWND window) {
    if (window == nullptr) {
        return false;
    }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked != 0;
    }
    return false;
}

bool IsWindowRenderable(HWND window) {
    return window != nullptr && IsWindow(window) && IsWindowVisible(window) != FALSE &&
           !IsWindowCloaked(window);
}

}  // namespace gw
