#pragma once

#include "app/host_services.h"

// 图标服务：固定项与文件图标提取排队、失败冷却、图片就绪回调。
#include <windows.h>

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace gw {

class AsyncJob;
class NotifyTarget;

class IconService {
public:
    explicit IconService(AppHostServices& services);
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

    bool ShouldAttemptIcon(const std::wstring& key);
    AppHostServices& services_;
    std::unique_ptr<AsyncJob> icon_job_;
    // 图标就绪通知只持有通知目标：服务停止后不再向旧窗口投递
    std::shared_ptr<NotifyTarget> icon_target_;
    std::set<std::wstring> pending_icons_;
    // 图标提取节流：失败后冷却 30 秒再重试，而不是整个会话永久缺图标
    std::map<std::wstring, std::uint64_t> icon_attempts_;
};

}  // namespace gw
