#include "app/scene_controller.h"

#include "app/app.h"
#include "app/app_constants.h"
#include "app/support/scene_support.h"
#include "base/log.h"
#include "base/messages.h"
#include "ui/island/island_window.h"

#include <string>
#include <vector>

namespace gw {

using app_support::RingPixels;
using app_support::SystemInputIdle;
using app_support::UsesSceneSample;

SceneController::SceneController(AppHostServices& services) : services_(services) {}

SceneController::~SceneController() = default;

void SceneController::ConfigureSceneGovernors() {
    dock_scene_governor_.Configure(appearance_, SurfaceRole::Dock, system_tone_);
    island_scene_governor_.Configure(appearance_, SurfaceRole::IslandCapsule, system_tone_);
}

void SceneController::ResetSceneBaselines() {
    dock_scene_governor_.Reset();
    island_scene_governor_.Reset();
    scene_availability_.Reset();
    RequestSceneSample();
}

void SceneController::EnterSceneFallback() {
    // 采集长期不可用：按系统色调与保守遮盖渲染，直到重新采到有效样本。
    // 保留"日常不回退"的语义，只有持续失败超过阈值才走到这里。
    dock_scene_ = SceneSample{};
    island_scene_ = SceneSample{};
    dock_scene_governor_.Reset();
    island_scene_governor_.Reset();
    if (scene_apply_deferred_) {
        // 拖出模态内只更新冻结样本，收口后统一下发
        return;
    }
    if (services_.dock != nullptr) {
        services_.dock->SetSceneSample(SceneSample{}, true);
    }
    if (services_.island != nullptr) {
        services_.island->SetSceneSample(SceneSample{}, SceneSample{}, true);
    }
}

void SceneController::ApplyAppearance(bool force, bool animate) {
    const Tone next = DetectSystemTone();
    if (!force && appearance_applied_ && next == system_tone_) {
        return;
    }
    const bool tone_changed = appearance_applied_ && next != system_tone_;
    system_tone_ = next;
    appearance_applied_ = true;
    ConfigureSceneGovernors();
    if (tone_changed) {
        // 系统色调改变会让所有墨色重新求解：冻结样本必须作废重判
        dock_scene_governor_.Reset();
        island_scene_governor_.Reset();
    }
    UpdateProbeState();
    // 交给窗口的永远只有已提交样本：raw 样本不得从任何旁路进入令牌解析。
    const bool island_clear = services_.guard_availability() == IslandAvailability::Clear;
    const SceneSample island_sample = island_clear ? island_scene_ : SceneSample{};
    if (services_.dock) {
        services_.dock->SetAppearance(appearance_, system_tone_, dock_scene_, animate);
    }
    if (services_.island) {
        services_.island->SetAppearance(appearance_, system_tone_, island_scene_, island_sample,
                                      animate);
    }
    RequestSceneSample();
}

void SceneController::SetThemeKind(ThemeKind kind) {
    appearance_ = kind;
    services_.preferences->appearance = ThemePreferenceValue(kind);
    dock_scene_governor_.Reset();
    island_scene_governor_.Reset();
    scene_availability_.Reset();
    ConfigureSceneGovernors();
}

void SceneController::UpdateProbeState() {
    const bool surfaces_visible =
        (services_.dock != nullptr && services_.preferences->dock_visible) ||
        (services_.island != nullptr && services_.preferences->island_visible);
    const bool needed = UsesSceneSample(appearance_) && surfaces_visible;
    if (needed && services_.guard_enabled()) {
        const ImmersiveSnapshot snapshot = services_.guard_snapshot();
        if (!snapshot.settled || session_occluding_ || snapshot.session_occluding ||
            backdrop_paused_) {
            // 抑制确认或主屏占用期间不启动新探针；已运行探针由 SyncBackdropProbe 暂停释放资源。
            return;
        }
    }
    if (needed) {
        if (!probe_) {
            probe_ = std::make_unique<BackdropProbe>();
        }
        if (!probe_started_) {
            probe_->Start(*services_.host, msg::kSceneSampleReady);
            probe_started_ = true;
        }
        return;
    }
    if (probe_started_) {
        probe_->Stop();
        probe_started_ = false;
    }
}

void SceneController::RequestSceneSample() {
    if (!probe_ || !probe_started_ || !UsesSceneSample(appearance_) || backdrop_paused_ ||
        *services_.host == nullptr) {
        return;
    }
    if (scene_request_armed_) {
        return;
    }
    // 事件只置脏：同一批窗口/主题/显示事件合并成一次采样，避免事件风暴打爆采集线程。
    if (SetTimer(*services_.host, kSceneTimer, kSceneCoalesceMs, nullptr) != 0) {
        scene_request_armed_ = true;
    } else {
        // 定时器不可用时退化为立即采样：宁可多采一次也不能丢掉这次环境变化
        IssueSceneRequests();
    }
}

void SceneController::IssueSceneRequests() {
    if (!probe_ || !probe_started_ || !UsesSceneSample(appearance_) || backdrop_paused_) {
        return;
    }
    std::vector<ProbeRequest> requests;
    if (services_.dock != nullptr && services_.preferences->dock_visible &&
        !services_.dock->ProbePaused()) {
        const RECT rect = services_.dock->final_rect();
        if (rect.right > rect.left && rect.bottom > rect.top) {
            requests.push_back(
                ProbeRequest{ProbeSurface::Dock, rect, RingPixels(services_.dock->dpi())});
        }
    }
    const bool island_request_allowed =
        services_.guard_availability() == IslandAvailability::Clear;
    if (services_.island != nullptr && services_.preferences->island_visible &&
        island_request_allowed && !session_occluding_) {
        const RECT rect = services_.island->final_rect();
        if (rect.right > rect.left && rect.bottom > rect.top) {
            requests.push_back(
                ProbeRequest{ProbeSurface::Island, rect, RingPixels(services_.island->dpi())});
        }
    }
    if (!requests.empty()) {
        // 只有真正投递了请求才推进兜底基准：空请求不会重置兜底周期
        last_scene_request_ms_ = GetTickCount64();
        probe_->Request(std::move(requests));
    }
}

void SceneController::ApplySceneSamples() {
    if (!probe_) {
        return;
    }
    if (!UsesSceneSample(appearance_)) {
        // 切回其它主题后迟到的样本直接丢弃，不能反向覆盖当前材质。
        probe_->TakeResults();
        return;
    }
    if (services_.island != nullptr && services_.island->DragOutActive()) {
        // OLE 模态循环内禁止重入绘制：提交只更新冻结样本，收口后统一下发
        scene_apply_deferred_ = true;
    }
    const bool island_clear = services_.guard_availability() == IslandAvailability::Clear;
    const uint64_t now = GetTickCount64();
    const std::vector<ProbeResult> results = probe_->TakeResults();
    for (const ProbeResult& result : results) {
        if (result.status == ProbeStatus::Timeout) {
            // 静态桌面没有新帧：良性状态，冻结样本继续有效，不得计入失败
            ++scene_timeout_count_;
            continue;
        }
        const bool sampled = result.status == ProbeStatus::Ok && result.stats.valid;
        if (!sampled) {
            ++scene_unavailable_count_;
            if (scene_availability_.Update(false, now)) {
                // 连续失败且持续超过阈值：回退保守材质，避免旧环境令牌永久冻结
                EnterSceneFallback();
            }
            if (++scene_unavailable_streak_ >= 2) {
                // 连续不可用说明环境已不可信：作废判定基线，但保留当前令牌冻结显示
                scene_unavailable_streak_ = 0;
                dock_scene_governor_.Reset();
                island_scene_governor_.Reset();
            }
            continue;
        }
        scene_unavailable_streak_ = 0;
        scene_availability_.Update(true, now);
        SceneSample sample;
        sample.p10 = result.stats.p10;
        sample.p50 = result.stats.p50;
        sample.p90 = result.stats.p90;
        sample.spread = result.stats.spread;
        sample.valid = true;
        sample.stamp_ms = now;
        if (result.surface == ProbeSurface::Island && !island_clear) {
            continue;
        }
        SceneGovernor& governor = result.surface == ProbeSurface::Dock
                                      ? dock_scene_governor_
                                      : island_scene_governor_;
        SceneGovernor::Decision decision;
        if (!governor.Offer(sample, now, &decision)) {
            // 死区内或节流中：采样很频繁但可见结果没变，这是零刷新的正常路径
            ++scene_noop_count_;
            if (governor.pending()) {
                // 判定器在等确认样本：主动补采，否则空闲态要等到下一个兜底周期
                RequestSceneSample();
            }
            continue;
        }
        ++scene_commit_count_;
        if (governor.pending()) {
            RequestSceneSample();
        }
        if (scene_apply_deferred_) {
            if (result.surface == ProbeSurface::Dock) {
                dock_scene_ = decision.sample;
            } else {
                island_scene_ = decision.sample;
            }
            continue;
        }
        if (result.surface == ProbeSurface::Dock) {
            dock_scene_ = decision.sample;
            if (services_.dock) {
                services_.dock->SetSceneSample(dock_scene_, decision.animate);
            }
        } else {
            island_scene_ = decision.sample;
            if (services_.island) {
                services_.island->SetSceneSample(island_scene_, island_scene_, decision.animate);
            }
        }
    }
}

void SceneController::SettleDeferredSceneApply() {
    if (!scene_apply_deferred_) {
        return;
    }
    scene_apply_deferred_ = false;
    // 模态结束后的首次下发直接落值：拖出期间环境可能已经变过多次，重播过渡只会显得抖动。
    // 采集已进入保守回退时没有已提交样本，仍必须把空样本下发，否则窗口一直停在旧环境材质上。
    const bool fallback = scene_availability_.fallback();
    if (services_.dock != nullptr && (dock_scene_governor_.has_committed() || fallback)) {
        services_.dock->SetSceneSample(dock_scene_, false);
    }
    if (services_.island != nullptr && (island_scene_governor_.has_committed() || fallback)) {
        services_.island->SetSceneSample(island_scene_, island_scene_, false);
    }
}

void SceneController::SyncBackdropProbe() {
    if (!services_.guard_present()) {
        UpdateProbeState();
        return;
    }
    const bool guard_enabled = services_.guard_enabled();
    const ImmersiveSnapshot snapshot = services_.guard_snapshot();
    const bool snapshot_occluding =
        guard_enabled && snapshot.settled && snapshot.session_occluding;
    if (session_occluding_ || snapshot_occluding) {
        // 屏幕被实际占用：立即暂停并释放 DDA 会话，演示模式不走到此分支。
        if (!backdrop_paused_) {
            backdrop_paused_ = true;
            if (probe_ && probe_started_) {
                probe_->SetPaused(true);
            }
        }
        return;
    }
    if (!guard_enabled) {
        if (backdrop_paused_) {
            backdrop_paused_ = false;
            if (probe_) {
                probe_->SetPaused(false);
            }
            // 暂停期间不积累样本：恢复后必须主动补采一次，否则材质会一直停在冻结值
            RequestSceneSample();
        }
        UpdateProbeState();
        return;
    }
    if (!CanResumeIslandProbe(snapshot.settled, snapshot.suppressed,
                              snapshot.session_occluding)) {
        // 抑制保持期与瞬时负向不解除暂停；若从未暂停（仅演示模式抑制），
        // UpdateProbeState 会避开被遮挡主屏并继续为 Dock 采样。
        UpdateProbeState();
        return;
    }
    if (backdrop_paused_) {
        backdrop_paused_ = false;
        if (probe_) {
            probe_->SetPaused(false);
        }
        RequestSceneSample();
    }
    UpdateProbeState();
}

void SceneController::OnOcclusionChanged(bool session_occluding) {
    session_occluding_ = session_occluding;
    SyncBackdropProbe();
}

void SceneController::OnSystemSettingsChanged(const wchar_t* area) {
    if (area == nullptr) {
        // 通用设置广播不一定涉及颜色：只刷新外观并重采，不作废判定基线
        ApplyAppearance(true);
        RequestSceneSample();
    } else if (lstrcmpiW(area, L"ImmersiveColorSet") == 0 ||
               lstrcmpiW(area, L"HighContrast") == 0 ||
               lstrcmpiW(area, L"Accessibility") == 0 ||
               lstrcmpiW(area, L"Wallpaper") == 0) {
        ApplyAppearance(true);
        ResetSceneBaselines();
    }
}

void SceneController::OnDisplayChanged() {
    ResetSceneBaselines();
    services_.schedule_display_configuration_check();
}

void SceneController::OnResume() {
    // 睡眠唤醒后桌面内容已不可信：冻结样本必须重新确认
    ResetSceneBaselines();
}

void SceneController::OnSessionChanged() {
    // 锁屏与解锁都会让程序侧的时间线出现空洞：恢复后重新采样
    ResetSceneBaselines();
}

void SceneController::OnPollTick(uint64_t now) {
    // 环境光采样：事件驱动为主，兜底周期按输入活跃度自适应。
    // 稳态器保证“采样频繁”不等于“提交频繁”，因此兜底可以保持较高频率。
    if (UsesSceneSample(appearance_)) {
        const uint64_t interval =
            SystemInputIdle(now) ? kSceneIdleFallbackMs : kSceneActiveFallbackMs;
        if (last_scene_request_ms_ == 0 || now - last_scene_request_ms_ >= interval) {
            RequestSceneSample();
        }
    } else {
        last_scene_request_ms_ = 0;
    }
    // 提交频率自检：静止桌面应当接近零提交，异常频繁说明判定失效而非环境在变
    if (now - last_scene_report_ms_ >= kSceneReportIntervalMs) {
        last_scene_report_ms_ = now;
        if (scene_commit_count_ >= kSceneReportCommitThreshold) {
            Log::Warn("环境光提交异常频繁 commits=" + std::to_string(scene_commit_count_) +
                      " noops=" + std::to_string(scene_noop_count_) +
                      " timeouts=" + std::to_string(scene_timeout_count_) +
                      " unavailable=" + std::to_string(scene_unavailable_count_));
        }
        scene_commit_count_ = 0;
        scene_noop_count_ = 0;
        scene_timeout_count_ = 0;
        scene_unavailable_count_ = 0;
    }
}

void SceneController::OnSceneTimer() {
    KillTimer(*services_.host, kSceneTimer);
    scene_request_armed_ = false;
    IssueSceneRequests();
}

void SceneController::ResetIslandGovernor() {
    island_scene_governor_.Reset();
}

void SceneController::ClearIslandSceneForSuppression() {
    island_scene_ = SceneSample{};
    // 抑制期整段没有采样：恢复后必须重新确认，不能把抑制前的旧结论直接当成当前环境
    island_scene_governor_.Reset();
    if (services_.island != nullptr) {
        services_.island->SetSceneSample(SceneSample{}, SceneSample{}, false);
    }
}

void SceneController::StopProbe() {
    if (probe_) {
        probe_->Stop();
        probe_.reset();
        probe_started_ = false;
    }
}

void SceneController::DisarmRequest() {
    scene_request_armed_ = false;
}

}  // namespace gw
