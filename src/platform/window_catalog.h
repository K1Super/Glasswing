#pragma once

#include "ui/core/image.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gw {

class IconCache;

struct RunningWindow {
    HWND hwnd{nullptr};
    std::wstring title;

    bool operator==(const RunningWindow& other) const = default;
};

struct RunningApp {
    std::wstring key;
    std::wstring name;
    std::wstring exe_path;
    std::wstring aumid;
    ImageRef icon;
    std::vector<RunningWindow> windows;

    bool operator==(const RunningApp& other) const = default;
};

struct CatalogSnapshot {
    std::vector<RunningApp> apps;
    std::uint64_t revision{0};
};

// 运行中应用目录：窗口枚举、进程路径、AUMID、图标提取全部在 MTA 工作线程完成，
// 仅在内容真正变化时发布新快照，UI 线程不做任何系统枚举。
class WindowCatalog {
public:
    WindowCatalog();
    ~WindowCatalog();

    WindowCatalog(const WindowCatalog&) = delete;
    WindowCatalog& operator=(const WindowCatalog&) = delete;

    void Start(HWND notify, std::shared_ptr<IconCache> icons);
    void Stop();
    void RequestStop();
    void WaitStopped(unsigned timeout_ms);
    void Refresh(bool force = false);
    std::shared_ptr<const CatalogSnapshot> Current() const;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace gw
