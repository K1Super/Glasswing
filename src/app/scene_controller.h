#pragma once

#include "app/host_services.h"

// 环境光场景协调：采样请求、稳态判定、主题下发、延迟结算与探针启停。
// 仅持有场景与外观状态，经 App 友元访问共享服务与窗口。
#include "platform/backdrop/backdrop_probe.h"
#include "ui/core/theme/scene_governor.h"
#include "ui/core/theme/theme.h"

#include <cstdint>
#include <memory>

namespace gw {


class SceneController {
public:
    explicit SceneController(AppHostServices& services);
    ~SceneController();

    SceneController(const SceneController&) = delete;
    SceneController& operator=(const SceneController&) = delete;

    void ConfigureSceneGovernors();
    void ResetSceneBaselines();
    void RequestSceneSample();
    void IssueSceneRequests();
    void ApplySceneSamples();
    void SettleDeferredSceneApply();
    void EnterSceneFallback();
    void ApplyAppearance(bool force, bool animate = true);
    void SetThemeKind(ThemeKind kind);
    void UpdateProbeState();
    void SyncBackdropProbe();
    void OnOcclusionChanged(bool session_occluding);
    void OnSystemSettingsChanged(const wchar_t* area);
    void OnDisplayChanged();
    void OnResume();
    void OnSessionChanged();
    void OnPollTick(uint64_t now);
    void OnSceneTimer();
    void ResetIslandGovernor();
    void ClearIslandSceneForSuppression();
    void StopProbe();
    void DisarmRequest();
    // App 编排访问：当前生效外观与启动期初始状态
    ThemeKind appearance() const { return appearance_; }
    void InitializeAppearance(ThemeKind kind, Tone system_tone) {
        appearance_ = kind;
        system_tone_ = system_tone;
    }

private:
    AppHostServices& services_;
    // 环境光稳态：raw 样本只进入判定器，窗口只消费已提交样本
    SceneGovernor dock_scene_governor_;
    SceneGovernor island_scene_governor_;
    SceneAvailabilityWatch scene_availability_;
    bool scene_request_armed_{false};
    uint64_t last_scene_request_ms_{0};
    int scene_unavailable_streak_{0};
    bool scene_apply_deferred_{false};
    uint64_t last_scene_report_ms_{0};
    uint32_t scene_commit_count_{0};
    uint32_t scene_noop_count_{0};
    uint32_t scene_timeout_count_{0};
    uint32_t scene_unavailable_count_{0};

    ThemeKind appearance_{ThemeKind::Adaptive};
    Tone system_tone_{Tone::Dark};
    SceneSample dock_scene_{};
    SceneSample island_scene_{};
    bool appearance_applied_{false};
    std::unique_ptr<BackdropProbe> probe_;
    bool probe_started_{false};
    bool session_occluding_{false};
    bool backdrop_paused_{false};
};

}  // namespace gw
