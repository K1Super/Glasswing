#include "platform/capture/clipboard_marker.h"

#include <windows.h>

#include <cstdint>

namespace gw::clipboard {
namespace {

UINT CopyMarkerFormat() {
    static const UINT format = RegisterClipboardFormatW(L"Glasswing.ClipboardCopy");
    return format;
}

}  // namespace

bool HasOwnCopyMarker() {
    const UINT format = CopyMarkerFormat();
    return format != 0 && IsClipboardFormatAvailable(format) != FALSE;
}

void MarkOwnCopy() {
    const UINT format = CopyMarkerFormat();
    if (format == 0) {
        return;
    }
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(std::uint8_t));
    if (memory == nullptr) {
        return;
    }
    void* target = GlobalLock(memory);
    if (target == nullptr) {
        GlobalFree(memory);
        return;
    }
    *static_cast<std::uint8_t*>(target) = 1;
    GlobalUnlock(memory);
    if (SetClipboardData(format, memory) == nullptr) {
        GlobalFree(memory);
    }
}

}  // namespace gw::clipboard
