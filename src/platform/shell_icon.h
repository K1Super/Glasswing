#pragma once

#include "ui/core/image.h"

#include <windows.h>

#include <string>

namespace gw {

std::wstring IconKey(const std::wstring& source, const std::wstring& aumid, int size);
// 提取应用图标：优先从 AUMID 的 AppsFolder 项取图，失败退回可执行文件或快捷方式本身。
ImageRef ExtractShellIcon(const std::wstring& source, const std::wstring& aumid, int size);
ImageRef ExtractHIconImage(HICON icon, int size);

}  // namespace gw
