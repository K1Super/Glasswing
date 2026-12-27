#pragma once

// 灵动岛布局与命中职责：三态尺寸、页内几何、滚动边界与统一命中模型。
// 该层为纯函数，不持有窗口状态，供绘制与输入共同使用。
#include "ui/core/geometry/geometry.h"
#include "ui/core/theme/theme.h"
#include "ui/island/island_timers.h"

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
// 灵动岛窗口像素矩形：主屏切换、工作区变化与 DPI 变化后按当前主屏快照重算。
// 水平居中于主屏，顶部避让原生任务栏；自动收起按进度上移且只保留顶部边缘条。
RECT ComputeIslandWindowRect(const RECT& monitor_bounds,
                             int taskbar_inset_px,
                             unsigned dpi,
                             const IslandMetrics& metrics,
                             float dock_hidden);
RectF ListRowRect(const IslandLayout& layout, int index, float scroll_offset);
RectF HoverPlayButton(const IslandMetrics& metrics);
// 截图卡片的缩略图区域：点击它用默认照片查看器打开原图
RectF ScreenshotThumbRect(const RectF& row);

// 面板内标题的单行裁剪策略：固定单行、超长以省略号收束，不换行、不滚动。
// 标题带与页签、进度、播放控件在几何上互不相交，长标题不可能遮挡按钮。
inline constexpr bool kPanelTitleSingleLineEllipsis = true;

// 品牌身份槽锚点：只由形态插值决定，与媒体是否在场无关。
// 有封面时封面接管该槽位，无封面时回落为品牌徽记；槽位在内容层平移作用域之外绘制，
// 任何内容族切换都不会让它位移。
struct PeekBrandLayout {
    float x{0.0f};
    float size{0.0f};
};
PeekBrandLayout ComputePeekBrandLayout(float t);

// 胶囊与速览共用的媒体条几何：身份槽、标题带与右侧控件
// 在一条左对齐坐标轴上连续排布，形变只是参数变化，不存在第二套布局。
// 身份槽宽度只由徽记尺寸决定，封面接管槽位时标题左轴不动。
struct PeekMediaLayout {
    RectF title{};
    RectF subtitle{};
    // 滚动窗口：左界贴住身份槽右缘、右界贴住右侧实体（常驻频谱、速览播放键），
    // 文字进出由真实元素承接，两端由固定淡出收束，窗口内不存在二值裁切线；
    // marquee_lead 为窗口左界到文字起点的静止留白，与静态标题左轴一致
    RectF marquee{};
    float marquee_lead{0.0f};
    // 胶囊右端的播放态指示
    RectF indicator{};
    // 速览态的完整播放键
    RectF play_button{};
    RectF progress{};
};
PeekMediaLayout ComputePeekMediaLayout(float t,
                                       float layout_width,
                                       float content_height);
// 合成器条带是否接管标题：仅在标题溢出、动效开启、形态稳定且条带就绪时
// 由条带视觉滚动；其余时刻由整片绘制路径呈现静态省略号。
bool MarqueeStripOwnsTitle(bool overflow,
                           bool animations_enabled,
                           bool stable_presentation,
                           bool strip_ready);
// 滚动溢出判据：以静态标题带宽度为唯一基准——静态放不下的标题必须滚动，
// 静态放得下的标题永不滚动，不存在两者之间的永久省略区间
bool MarqueeTitleOverflows(float measured_width, float static_span);

// 自动收起进度达到该值后，标题带已完全离开可视区
inline constexpr float kDockTitleHiddenProgress = 0.999f;

// 自动收起期间标题条带继续随窗口移动，只有完全收进边缘条后才停用；
// 条带与静态回落不在收起过程中切换，避免任何一帧呈现方式错位。
bool MarqueeStripTracksDock(float dock_hidden);

// 滚动字幕两端的淡出长度：不超过视口宽的固定比例，保证任意带宽都有实心可读区
float PeekTitleFadeDip(float viewport_span);

struct PeekMorphTitleAlphas {
    // 滚动副本不透明度：保留重复副本，由交叉淡化收掉，避免宽视口里副本瞬间消失
    float scroll{1.0f};
    // 起点完整标题不透明度：在标题接近放下时淡入，放下时完成
    float full{0.0f};
    // 是否处于“胶囊放不下、速览放得下”的标题收敛过程
    bool settling{false};
};

// 形变期标题交叉淡化：标题在胶囊放不下、速览放得下时，随标题带变宽
// 从滚动副本平滑过渡到起点完整标题；两端都放不下保持滚动，胶囊就能放下时
// 直接由完整标题承担，避免溢出翻转时从中间相位跳回起点。
PeekMorphTitleAlphas ComputePeekMorphTitleAlphas(float title_width,
                                                 float static_span,
                                                 float compact_span,
                                                 float peek_span);

// 媒体在场交接：旧内容先退场、媒体内容后入场，两段不重叠。
// handoff 为真表示出现方向存在旧内容（速览环境文案/展开空态）；
// 胶囊态没有旧内容，媒体直接淡入。消失方向由同一相位反向经过同两条曲线。
float MediaPresenceAlpha(float presence, bool handoff);
float AmbientPresenceAlpha(float presence);
// 换曲交叉淡化：旧内容先退场，新内容后入场，两段不重叠
float MediaSwapOutAlpha(float swap);
float MediaSwapInAlpha(float swap);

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

// 键盘焦点可见性：返回把指定条目所在行带入视口所需的最小滚动偏移。
// 已完整可见时保持当前值；越界或无效几何按 max_scroll 夹取。
float ScrollToRevealRow(int index,
                        int columns,
                        float row_height,
                        float row_gap,
                        float view_height,
                        float current_scroll,
                        float max_scroll);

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
    // 形变期命中与绘制必须共用插值度量；false 时按 state 取目标度量
    IslandMetrics metrics{};
    bool metrics_valid{false};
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

// 闲置收起裁决：媒体播放期属于常驻展示，既不收起也不允许闲置期继续累积；
// 界面阻断条件（展开、悬停、拖拽等）同样只复位闲置期。
// 裁决与执行分离，收起策略只在这里定义一次，看护循环不得内联阈值判断。
struct IdleHideDecision {
    bool hide{false};
    bool reset_idle{false};
};
IdleHideDecision EvaluateIdleHide(bool media_playing,
                                  bool can_auto_hide,
                                  bool already_hidden,
                                  double idle_seconds);

}  // namespace gw
