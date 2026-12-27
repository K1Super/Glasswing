#pragma once

#include "ui/island/island_collaborator.h"

#include "ui/island/island_signal.h"

#include <vector>

namespace gw {


// 信号呈现协作者：复制/截图紧凑提示状态机、相位、截止、交接与退出。
class IslandSignalPresenter : public IslandCollaborator {
public:
    IslandSignalPresenter(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    void SetQuitting();
    bool SignalCoversResidentContent() const;
    SignalActiveInput SignalActiveInputAt(double now) const;
    void TriggerSignalGesture(double now);
    void OnCaptureNotices(std::vector<CaptureNotice> notices);
    void EnqueueSignal(const CaptureNotice& notice, double now);
    void PumpSignal(double now);
    void BeginEntering(const CaptureNotice& notice, double now);
    void ResumeFromExit(const CaptureNotice& notice, double now);
    void BeginExit(double now);
    void FinishSignal(double now);
    bool AdvanceSignalFrame(double now);
    void AdvanceSignalDeadline(double now);
    void CancelActiveSignal(bool clear_pending);
    void ClearSignal();
    // 语言切换：按保存的通知来源重新解析当前提示文案
    void OnLanguageChanged();
    double NextSignalDeadline() const;

};

}  // namespace gw
