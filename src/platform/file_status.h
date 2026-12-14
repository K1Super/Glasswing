#pragma once

#include <windows.h>

#include <memory>
#include <string>

namespace gw {

// 暂存路径状态缓存：文件系统查询全部在专用工作线程执行，
// 绘制与命中测试只读缓存，网络路径或离线设备不会阻塞界面线程。
class FileStatusCache {
public:
    enum class State { Unknown, Missing, File, Folder };

    FileStatusCache();
    ~FileStatusCache();

    FileStatusCache(const FileStatusCache&) = delete;
    FileStatusCache& operator=(const FileStatusCache&) = delete;

    void SetNotifyWindow(HWND window);
    // 只读缓存，不触发探测
    State Peek(const std::wstring& path) const;
    // 读取缓存；未知时排队一次后台探测
    State Query(const std::wstring& path);
    void Forget(const std::wstring& path);
    void Stop();
    void RequestStop();
    void WaitStopped(unsigned timeout_ms);

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    HWND notify_{nullptr};
};

}  // namespace gw
