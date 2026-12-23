#pragma once

#include <windows.h>

#include <string>

namespace gw {

class IslandWindow;

// 反馈协作者：toast、复制反馈与统一反馈定时器。
class IslandFeedback {
public:
    explicit IslandFeedback(IslandWindow& owner) : owner_(owner) {}

    void ShowToast(std::wstring text, bool success);
    void ClearToast();
    float ToastAlpha() const;
    void StartFeedbackTimer(UINT milliseconds);
    void ArmFeedbackTimer();
    void OnCopyCompleted();
    void OnFeedbackTimer();

private:
    IslandWindow& owner_;
};

}  // namespace gw
