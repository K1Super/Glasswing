#pragma once

#include <windows.h>

namespace gw {

// 窗口对象事件到目录刷新动作的映射：生命周期事件立即刷新并复核，
// 标题变化只做去抖复核，其余事件忽略，避免无关事件引发全量枚举
enum class CatalogEventAction { Ignore, RefreshNow, RefreshSettled };

inline CatalogEventAction ClassifyCatalogEvent(DWORD event,
                                               LONG object_id,
                                               LONG child_id,
                                               HWND window) {
    if (window == nullptr || object_id != OBJID_WINDOW || child_id != 0) {
        return CatalogEventAction::Ignore;
    }
    switch (event) {
        case EVENT_OBJECT_CREATE:
        case EVENT_OBJECT_DESTROY:
        case EVENT_OBJECT_SHOW:
        case EVENT_OBJECT_HIDE:
        case EVENT_OBJECT_CLOAKED:
        case EVENT_OBJECT_UNCLOAKED:
            return CatalogEventAction::RefreshNow;
        case EVENT_OBJECT_NAMECHANGE:
            return CatalogEventAction::RefreshSettled;
        default:
            return CatalogEventAction::Ignore;
    }
}

}  // namespace gw
