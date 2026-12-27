#pragma once

#include <string>
#include <vector>

// 文件剪贴板：把暂存路径以 CF_HDROP 放入剪贴板，并写入 Preferred DropEffect，
// 作为拖出的键盘替代路径。调用方必须位于已初始化 COM 的界面线程。
namespace gw {

bool SetFileClipboard(void* owner, const std::vector<std::wstring>& paths, bool cut);

}  // namespace gw
