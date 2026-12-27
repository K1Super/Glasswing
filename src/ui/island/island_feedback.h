#pragma once

#include "base/i18n/strings.h"
#include "ui/island/island_collaborator.h"

#include <windows.h>

#include <cstddef>
#include <string>

namespace gw {


// 反馈协作者：toast、复制反馈与统一反馈定时器。
class IslandFeedback : public IslandCollaborator {
public:
    IslandFeedback(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    // 词条 Toast：语言切换时就地重建文案；计数词条在展示时填入数量
    void ShowToast(i18n::StringId id, bool success);
    void ShowToast(i18n::StringId id, std::size_t count, bool success);
    // 动态文本 Toast：不参与语言重建（例如已解析的信号文案）
    void ShowToast(std::wstring text, bool success);
    // 语言切换：按保存的词条 id 重新解析当前可见 Toast
    void OnLanguageChanged();
    void ClearToast();
    float ToastAlpha() const;
    void StartFeedbackTimer(UINT milliseconds);
    void ArmFeedbackTimer();
    void OnCopyCompleted();
    void OnFeedbackTimer();

private:
    // 展示唯一的落地点：词条来源与展示时长在同一处写入
    void PresentToast(std::wstring text, i18n::StringId id, bool has_count,
                      std::size_t count, bool success);
};

}  // namespace gw
