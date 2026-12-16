#pragma once

// 灵动岛布局与命中职责：三态尺寸、页内几何、滚动边界与统一命中模型。
// 该层为纯函数，不持有窗口状态，供绘制与输入共同使用。
#include "ui/core/geometry.h"
#include "ui/core/theme.h"

#include <cstdint>
#include <string>

namespace gw {

// 灵动岛只有三种形态：静止胶囊、悬停速览、展开面板。
// 状态名描述形态而不是触发方式，悬停只是进入速览的触发条件。
enum class IslandState { Compact, Peek, Expanded };
// 页签顺序即视觉顺序：剪贴板紧跟媒体，日常最高频的两类内容排在最前。
enum class IslandTab { Media, Clipboard, Screenshots, Files };

inline constexpr int kIslandTabCount = 4;

struct IslandMetrics {
    float width{0.0f};
    float height{0.0f};
    float radius{0.0f};
};

// 灵动岛三种呈现尺寸；展开态是收起态的可预测放大，符合 Live Activity 的展开语义。
IslandMetrics MetricsFor(IslandState state);
// 形变过程中的连续几何：宽高与圆角分别插值，锚点固定在屏幕顶部中央。
IslandMetrics InterpolateMetrics(const IslandMetrics& from, const IslandMetrics& to, float t);

struct IslandLayout {
    RectF content{};
    RectF header{};
    RectF segmented{};
    RectF tab[kIslandTabCount]{};
    RectF art{};
    RectF title{};
    RectF artist{};
    RectF meta{};
    RectF progress_hit{};
    RectF progress_track{};
    RectF previous{};
    RectF play{};
    RectF next{};
    RectF list{};
    RectF clear_button{};
    RectF drop_zone{};
    float row_height{56.0f};
    int visible_rows{0};
};

IslandLayout ComputeLayout(IslandState state,
                           IslandTab tab,
                           float content_width,
                           float content_height,
                           int clipboard_count,
                           int file_count,
                           int screenshot_count);
RectF ListRowRect(const IslandLayout& layout, int index, float scroll_offset);
RectF HoverPlayButton(const IslandMetrics& metrics);
// 文件行操作按钮几何：绘制与命中同源
RectF FileShowRect(const RectF& row);
RectF FileRemoveRect(const RectF& row);
// 剪贴板行的行内动作按钮：复制与移除并排，几何与文件行完全同源，
// 保证两类列表的操作区在同一视觉列上对齐。
RectF ClipboardCopyRect(const RectF& row);
RectF ClipboardRemoveRect(const RectF& row);
// 截图预览：图像区、元信息行与四枚动作按钮共用同一几何契约。
RectF ScreenshotPreviewImageRect(const IslandLayout& layout);
RectF ScreenshotPreviewMetaRect(const IslandLayout& layout);
RectF ScreenshotPreviewActionRect(const IslandLayout& layout, int index);

// 交互命中：绘制层与输入层共用同一几何契约，避免三处各自推导命中区域。
struct IslandHit {
    enum class Kind {
        None,
        Expand,
        PeekPlay,
        Tab,
        Play,
        Previous,
        Next,
        Progress,
        Clear,
        ClipboardRow,
        ClipboardRemove,
        ScreenshotRow,
        ScreenshotCopy,
        ScreenshotRemove,
        ScreenshotPreview,
        ScreenshotPreviewCopy,
        ScreenshotPreviewOpen,
        ScreenshotPreviewReveal,
        ScreenshotPreviewRemove,
        FileRow,
        FileShow,
        FileRemove,
        ListSurface,
        DropZone,
        Blank,
    };

    Kind kind{Kind::None};
    int index{-1};
    // 控件存在但当前不可执行（例如不可切歌）时为 false：光标保持箭头，
    // 按下也不会被当成空白区关闭面板。
    bool enabled{false};

    bool operator==(const IslandHit& other) const = default;
    bool actionable() const;
    // 列表行与列表空白都可以发起拖动滚动
    bool scrollable() const;
};

// 预览动作索引到命中类型的唯一映射：绘制与命中不得各自维护一份
IslandHit::Kind ScreenshotPreviewActionKind(int index);

struct IslandHitInput {
    IslandState state{IslandState::Compact};
    IslandTab tab{IslandTab::Media};
    float x{0.0f};
    float y{0.0f};
    int clipboard_count{0};
    int file_count{0};
    int screenshot_count{0};
    // 当前页的滚动偏移：命中只发生在单页上，无需按页分别传入
    float scroll{0.0f};
    int hover_row{-1};
    // 截图预览打开时，整个列表区被预览界面接管
    bool screenshot_open{false};
    bool media_available{false};
    bool media_can_toggle{false};
    bool media_can_previous{false};
    bool media_can_next{false};
    bool media_can_seek{false};
};

// 命中点位于胶囊/面板之外时返回 None。
IslandHit HitTestIsland(const IslandHitInput& input);

// 形态切换的内容交接：旧内容先退场、新内容后入场，两段不重叠，
// 避免两个完整布局在同一个窗口里叠画产生重影。
float ContentOutAlpha(float morph_unit);
float ContentInAlpha(float morph_unit);

// 列表滚动：n 行内容高度只包含 n-1 个行间距，与绘制几何同源。
float ListContentHeight(int count, float row_height, float gap);
float MaxScrollOffset(int count, float row_height, float gap, float view_height);

std::wstring FormatDuration(double seconds);
std::wstring FormatClock(std::uint64_t unix_ms);

namespace island_timing {

constexpr float kExpandSeconds = 0.34f;
constexpr float kPeekSeconds = 0.32f;
constexpr float kCompactSeconds = 0.26f;
constexpr float kCollapseSeconds = 0.30f;
constexpr float kTabTransitionSeconds = 0.14f;
constexpr float kToastSeconds = 1.8f;
constexpr float kToastInSeconds = 0.16f;
constexpr float kToastOutSeconds = 0.22f;
// 按下后移动超过该距离才进入滚动，避免点击时的手抖被识别成拖动
constexpr float kDragThresholdDip = 6.0f;

constexpr int kPeekIntentMs = 160;
constexpr int kPeekLeaveMs = 160;
// 指针抖动容差：意图计时内小于该位移不重置，避免持续微动饿死悬停展开
constexpr float kHoverJitterDip = 3.0f;
// 最长悬停兜底：持续在岛内移动超过该时长仍进入速览，避免抖动无限推迟
constexpr int kHoverMaxDwellMs = 600;
// 悬停巡检周期：胶囊期防止漏发离开导致抑制残留，速览期负责自愈收起
constexpr int kHoverAuditMs = 120;

// 自动隐藏：闲置后整体上移，只在屏幕顶端保留一条玻璃边缘条。
// 有媒体播放时延长闲置判定，常驻信息不因短暂停顿立刻消失。
constexpr int kAutoHideMs = 5000;
constexpr int kAutoHideMediaMs = 12000;
constexpr float kDockStripDip = 8.0f;

// 行内移除的二次确认窗口：期间再次点击同一按钮才真正删除条目
constexpr float kConfirmRemoveSeconds = 2.4f;
constexpr float kCopiedFeedbackSeconds = 1.2f;
// 预览打开后的双击保护窗口：第二次点击不立即关闭刚展开的预览
constexpr float kPreviewOpenGuardSeconds = 0.25f;

}  // namespace island_timing

}  // namespace gw
