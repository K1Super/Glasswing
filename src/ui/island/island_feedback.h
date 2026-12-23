#pragma once

#include "ui/island/island_collaborator.h"

#include <windows.h>

#include <string>

namespace gw {


// 反馈协作者：toast、复制反馈与统一反馈定时器。
class IslandFeedback : public IslandCollaborator {
public:
    IslandFeedback(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    void ShowToast(std::wstring text, bool success);
    void ClearToast();
    float ToastAlpha() const;
    void StartFeedbackTimer(UINT milliseconds);
    void ArmFeedbackTimer();
    void OnCopyCompleted();
    void OnFeedbackTimer();

};

}  // namespace gw
