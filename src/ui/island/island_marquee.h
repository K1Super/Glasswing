#pragma once

#include "ui/core/geometry/geometry.h"
#include "ui/island/island_collaborator.h"

#include <windows.h>

#include <d2d1.h>

#include <string>

namespace gw {

class Painter;

// 轮播协作者：请求登记、栅格缓存、轮询、条带重建与冻结补偿。
class IslandMarquee : public IslandCollaborator {
public:
    IslandMarquee(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    void BeginFrame();
    // 登记本帧轮播需求：返回 true 表示条带已接管标题，
    // 绘制层不再绘制标题；其余情况由相位一致的静态回落呈现，不产生应用帧。
    // viewport 为滚动窗口（由两侧实体界定的可见区），lead 为窗口左界到文字起点
    // 的静止留白；static_span 为静态标题带宽度，是滚动是否发生的唯一判据；
    // settling 表示当前处于“胶囊放不下、速览放得下”的形变交叉淡化期
    bool RegisterFrameRequest(Painter& painter,
                              const std::wstring& title,
                              const RectF& viewport,
                              float lead,
                              float static_span,
                              float content,
                              bool freeze_marquee,
                              float opacity = 1.0f,
                              bool settling = false);
    HRESULT ApplyMarqueeStrip(Painter& painter);
    void UpdateMarqueePoll();
    void StopMarqueePoll();
    HRESULT DrawCompositorLayers(Painter& painter);
    void CompensateMarqueeFreeze(double now);
    void OnStripPollTimer();
    // 当前呈现相位（dip）：条带与静态回落共用；冻结时返回冻结值。
    float PresentationPhaseDip(double now) const;
    // 静态回落是否可按当前相位绘制：条带就绪、动效开启、羽化有效；
    // 正常态要求标题仍溢出；形变交叉淡化期允许标题已放得下，
    // 由滚动副本淡出、起点完整标题淡入完成过渡。
    bool PhaseAwareTitleReady(const std::wstring& title,
                              float static_span,
                              float viewport_width,
                              bool settling);
    float StaticTitleWidth() const;
    float StaticCycleDip() const;
    // 标题不可见或交接结束后冻结相位；再次接管从冻结值接续。
    void FreezePhase(double now);
    // 换标题或复位：相位归零并从当前时刻重新计时。
    void ResetPhase(double now);
    // 锁屏/睡眠：隐藏条带并冻结相位，唤醒后从离开位置重启，不追补冻结时长。
    void SuspendForSession(double now);

private:
    // 条带是否已就绪可接管标题：只有 Ready 才允许条带滚动
    bool StripReady();
    bool MarqueeStripStable() const;
    // 相位时钟从冻结值继续推进：锚点时间设为当前时刻。
    void EnsurePhaseRunning(double now);
    // 周期重定基：量化周期变化（DPI/显示器档位切换）时保持可见相位，
    // 只做整周期折算，绝不归零重置。
    void RetunePhaseCycle(float cycle_dip, double now);
    // 布防条带轮询：渲染帧与定时器共用同一入口，同间隔不重复装箱
    void ArmMarqueePoll(unsigned interval);

};

}  // namespace gw
