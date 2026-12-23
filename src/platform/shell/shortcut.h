#pragma once

#include <string>
#include <vector>

namespace gw {

struct LaunchEntry {
    std::wstring key;
    std::wstring name;
    std::wstring target;
    std::wstring aumid;
    // 解析后的可执行文件身份（快捷方式取真实目标），用于与运行中应用配对。
    std::wstring exe;
    std::wstring icon_source;
};

// 解析拖入的可执行文件、快捷方式、网址快捷方式或目录；不支持的普通文件返回 false。
bool DescribeLaunchPath(const std::wstring& path, LaunchEntry* out);
bool DescribeLaunchPaths(const std::vector<std::wstring>& paths,
                         std::vector<LaunchEntry>* out);

bool LaunchEntryNow(const LaunchEntry& entry);
bool LaunchPinnedTarget(const std::wstring& target, const std::wstring& aumid);
bool OpenPath(const std::wstring& path);
bool RevealPath(const std::wstring& path);
// 交互路径专用：立即返回，把外壳动作投递到独立后台线程。
// 打开与定位互不排队，也不会占用共享的动作队列
bool OpenPathAsync(std::wstring path);
bool RevealPathAsync(std::wstring path);

}  // namespace gw
