#pragma once

// 图标服务：固定项与文件图标提取排队、失败冷却、图片就绪回调。
#include <windows.h>

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace gw {

class App;
class AsyncJob;

class IconService {
public:
    explicit IconService(App& owner);
    ~IconService();

    IconService(const IconService&) = delete;
    IconService& operator=(const IconService&) = delete;

    void CreateJob(HWND host);
    void PreloadPinnedIcons();
    void QueueFileIcon(const std::wstring& path, int size);
    void OnImagesReady();
    void RequestStop();
    void JoinFor(unsigned timeout_ms);
    void Reset();

private:
    friend class App;

    bool ShouldAttemptIcon(const std::wstring& key);

    App& owner_;
    std::unique_ptr<AsyncJob> icon_job_;
    std::set<std::wstring> pending_icons_;
    // 图标提取节流：失败后冷却 30 秒再重试，而不是整个会话永久缺图标
    std::map<std::wstring, std::uint64_t> icon_attempts_;
};

}  // namespace gw
