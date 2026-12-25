#pragma once

#include "base/image.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>

namespace gw {

// 系统媒体会话快照：后台 MTA 线程采集，UI 线程按 revision 消费并以捕获时刻外推进度。
struct MediaSnapshot {
    bool available{false};
    bool playing{false};
    bool can_previous{false};
    bool can_toggle{false};
    bool can_next{false};
    bool can_seek{false};
    std::wstring title;
    std::wstring artist;
    // 来源应用 AUMID：次级信息回退与跨会话封面隔离都以它为身份
    std::wstring source_app;
    double position_seconds{0.0};
    double duration_seconds{0.0};
    double playback_rate{1.0};
    std::uint64_t captured_ms{0};
    ImageRef artwork;

    bool operator==(const MediaSnapshot& other) const = default;
};

struct MediaSnapshotRef {
    std::shared_ptr<const MediaSnapshot> snapshot;
    std::uint64_t revision{0};
};

// 媒体会话服务：与窗口系统解耦，所有 WinRT 调用在专用 MTA 线程串行执行，
// 命令优先于刷新，控制后立即回读状态，界面不会出现按钮与播放态脱节。
class MediaSession {
public:
    MediaSession();
    ~MediaSession();

    MediaSession(const MediaSession&) = delete;
    MediaSession& operator=(const MediaSession&) = delete;

    void SetNotifyWindow(HWND window);
    MediaSnapshotRef Current();
    // 完整刷新：读取会话、传输态与元数据，并按需补封面。
    // 媒体状态没有周期刷新：所有调用都来自系统会话事件、播放命令或显示边沿。
    void Refresh();
    // 传输态刷新：时间轴事件只回读播放态与进度，不重读元数据与封面
    void RefreshTransport();

    bool TogglePlayPause();
    bool SkipNext();
    bool SkipPrevious();
    bool Seek(double seconds);
    void Stop();
    // 退出协调：先发停止信号让所有服务并行收尾，再在统一预算内等待
    void RequestStop();
    void WaitStopped(unsigned timeout_ms);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace gw
