#pragma once

// 目录监听职责：把 ReadDirectoryChangesW 的异步细节封装为一次阻塞调用。
// 该层不关心文件内容与业务语义，只负责在目录出现新文件时回调。
#include <windows.h>

#include <functional>
#include <string>
#include <string_view>

namespace gw::folder_watch {

// 在调用线程阻塞监听目录；stop_event 触发或目录不可用时返回。
// filter 与 on_file 都在调用线程执行，必须保持轻量、不得阻塞。
void Watch(HANDLE stop_event,
           const std::wstring& folder,
           const std::function<bool(std::wstring_view)>& filter,
           const std::function<void(const std::wstring&)>& on_file);

}  // namespace gw::folder_watch
