#include "platform/clipboard/file_clipboard.h"

#include <windows.h>
#include <objidl.h>
#include <shlobj_core.h>
#include <shellapi.h>

#include <cstring>
#include <cwchar>

namespace gw {
namespace {

// 剪贴板可能被其他进程短暂占用：只做有限重试，失败返回 false 由调用方提示
bool OpenWithRetry(HWND owner) {
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (OpenClipboard(owner) != FALSE) {
            return true;
        }
        Sleep(2);
    }
    return false;
}

bool PutDropEffect(bool cut) {
    const UINT format = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (format == 0) {
        return false;
    }
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (memory == nullptr) {
        return false;
    }
    auto* effect = static_cast<DWORD*>(GlobalLock(memory));
    if (effect == nullptr) {
        GlobalFree(memory);
        return false;
    }
    *effect = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    GlobalUnlock(memory);
    if (SetClipboardData(format, memory) == nullptr) {
        GlobalFree(memory);
        return false;
    }
    return true;
}

}  // namespace

bool SetFileClipboard(void* owner, const std::vector<std::wstring>& paths, bool cut) {
    if (paths.empty()) {
        return false;
    }
    size_t total_chars = 0;
    for (const auto& path : paths) {
        total_chars += path.size() + 1;
    }
    const size_t bytes = sizeof(DROPFILES) + (total_chars + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (memory == nullptr) {
        return false;
    }
    auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
    if (drop == nullptr) {
        GlobalFree(memory);
        return false;
    }
    drop->pFiles = sizeof(DROPFILES);
    drop->fWide = TRUE;
    auto* text = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(drop) + sizeof(DROPFILES));
    for (const auto& path : paths) {
        std::wmemcpy(text, path.c_str(), path.size());
        text += path.size();
        *text++ = L'\0';
    }
    *text = L'\0';
    GlobalUnlock(memory);

    const HWND window = static_cast<HWND>(owner);
    if (!OpenWithRetry(window)) {
        GlobalFree(memory);
        return false;
    }
    if (EmptyClipboard() == FALSE) {
        CloseClipboard();
        GlobalFree(memory);
        return false;
    }
    if (SetClipboardData(CF_HDROP, memory) == nullptr) {
        CloseClipboard();
        GlobalFree(memory);
        return false;
    }
    // 移动语义必须在 CF_HDROP 之后写入；失败时已写入的文件列表仍可用，
    // 目标默认按复制处理，不会误删源文件
    PutDropEffect(cut);
    CloseClipboard();
    return true;
}

}  // namespace gw
