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
// 三态尺寸包络：表面容量按该包络一次分配，形变全程不需要重建合成表面。
IslandMetrics IslandSurfaceEnvelope();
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
    RectF drop_zone{};
    float row_height{56.0f};
    // 行间距按页取值：列表页 4dip，暂存网格 8dip；绘制、命中与滚动只能读该字段
    float row_gap{4.0f};
    // 网格列数：仅暂存页大于 0，其余页为 0 表示单列列表
    int columns{0};
    int visible_rows{0};
};

IslandLayout ComputeLayout(IslandState state,
                           IslandTab tab,
                           float content_width,
                           float content_height,
                           int file_count);
RectF ListRowRect(const IslandLayout& layout, int index, float scroll_offset);
RectF HoverPlayButton(const IslandMetrics& metrics);
// 截图卡片的缩略图区域：点击它用默认照片查看器打开原图
RectF ScreenshotThumbRect(const RectF& row);

// 暂存网格：行的数量、格子几何与坐标反查。
// 索引约定为行主序（index = 行 × 列数 + 列），绘制、命中与拖出快照共用。
int GridRowCount(int count, int columns);
RectF GridCellRect(const IslandLayout& layout, int index, float scroll_offset);
// 返回格子索引；格子间隙归前一格，末行空槽与列表外返回 -1
int GridIndexAt(const IslandLayout& layout, float x, float y, float scroll_offset, int count);
// 内容行数：网格页按行、列表页按条目，滚动边界统一经由该入口
int ContentRowCount(const IslandLayout& layout, int count);

// 滚动吸附：把滚动目标对齐到整行步长；末段允许非整行，clamp 优先，
// 保证 max_scroll 不是步长整数倍时最后一行仍能完整到达。
float SnapScrollToRow(float value, float step, float max_scroll);

// 交互命中：绘制层与输入层共用同一几何契约，避免三处各自推导命中区域。
// 表面分为四层：控件、内容表面、壳层留白、窗口之外；
// 只有壳层留白是面板内的关闭目标，内容表面一律惰性。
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
        ClipboardRow,
        ScreenshotRow,
        // 截图卡片缩略图：点击用默认照片查看器打开原图
        ScreenshotImage,
        // 暂存网格的单个格子：悬停高亮、右键菜单操作、按住外拖
        FileCell,
        // 内容表面：封面、文字、控件与页签之间的缝隙、页头带、行间隙、
        // 列表空区、网格空槽。惰性表面既不关闭面板也不穿透，
        // 列表视口内的惰性面仍可发起拖动滚动。
        ContentSurface,
        // 空暂存投放区：文件投放表面，按下不关闭也不滚动
        DropZone,
        // 壳层留白：内边距环、圆角衬边、页签带两侧留白，
        // 这是面板内唯一的关闭目标
        ShellBlank,
    };

    Kind kind{Kind::None};
    int index{-1};
    // 控件存在但当前不可执行（例如不可切歌）时为 false：光标保持箭头，
    // 按下也不会被当成关闭目标。
    bool enabled{false};

    bool operator==(const IslandHit& other) const = default;
    bool actionable() const;
    // 控件、行、格子与列表视口的内容表面都可以发起拖动滚动
    bool scrollable() const;
};

// 壳层留白带：面板内唯一可关闭区域。
// 判定为正向集合——只有内边距环与圆角衬边（落在圆角内容之外）、
// 以及页签带内页签行两侧的留白属于该带，其余位置一律是内容表面。
// 传入坐标须已确认落在窗口矩形之内。
bool ShellBlankContains(const IslandLayout& layout, float radius, float x, float y);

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
    bool media_available{false};
    bool media_can_toggle{false};
    bool media_can_previous{false};
    bool media_can_next{false};
    bool media_can_seek{false};
};

// 命中点位于胶囊/面板之外时返回 None。
IslandHit HitTestIsland(const IslandHitInput& input);

// 暂存格子按住后的手势归属：点击、拖动滚动与拖出三者互斥。
// 拖出以"指针离开面板"为物理前提；滚动中要转入拖出，
// 指针必须在离开面板之后继续外移一段距离，避免正常滚动被劫持成文件拖拽。
enum class RowDragIntent { None, Scroll, DragOut };
RowDragIntent ClassifyRowDrag(float dx,
                              float dy,
                              bool pointer_outside,
                              float outside_extra,
                              bool scrolling);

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
// 拖出的出界位移门槛：格子内任意点距面板边缘至少 18dip，
// 因此"离开面板"本身已满足该门槛，它只用于兜住几何变更后的假出界
constexpr float kDragOutTravelDip = 12.0f;
// 滚动中转出：离开面板后还需继续外移的径向距离；
// 常规滚动在面板内完成，不会达到该门槛
constexpr float kDragOutOutsideExtraDip = 24.0f;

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

// 复制成功后的提示展示时长
constexpr float kCopiedFeedbackSeconds = 1.2f;

}  // namespace island_timing

}  // namespace gw
