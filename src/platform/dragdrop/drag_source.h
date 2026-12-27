#pragma once

#include "base/image.h"

#include <windows.h>
#include <objidl.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gw {

// 拖出结果：Move 表示原数据已确认不在原处（条目可移除）；
// Copy 表示目标复制、原数据未动（条目保留）；Failed 表示结果无法确认。
enum class DragOutResult { Copy, Move, Cancelled, Failed };

// 拖拽回执分类：先看 HRESULT 再看效果位。
// MOVE 与 COPY 同时置位时按 Copy 处理，保守地不触碰源数据。
DragOutResult ClassifyDropResult(HRESULT hr, DWORD effect);

// 路径存在性三态：查询失败与确认不存在必须分开，
// 否则网络瞬断或超长路径会被误判成"已移走"而错误移除条目。
enum class PathPresence { Present, Absent, Unknown };

// 移动收尾的平台操作：存在性查询与外壳删除单独导出，
// 供工作线程执行原数据确认；界面线程只做回执分类，绝不直接调用
PathPresence QueryPathPresence(const std::wstring& path);
bool RemovePathViaShell(const std::wstring& path);

struct SourceMoveOps {
    std::function<PathPresence(const std::wstring&)> presence;
    std::function<bool(const std::wstring&)> remove;
};

// 移动收尾：只有目标通过移动回执与粘贴回执同时声明"已完成未优化移动"时，
// 才由源端删除原数据（协议义务）；其余情况只确认原数据是否已被目标移走。
// 返回 true 表示原数据确认已不在原处。
bool ConfirmSourceMoved(const std::vector<std::wstring>& paths,
                        bool source_delete_required,
                        const SourceMoveOps& ops);

// 创建文件拖放数据对象：只暴露 CF_HDROP，同时接收壳注入的拖拽图像与移动回执。
// 与拖出会话共用同一实现，测试可直接对接口做契约验证。
Microsoft::WRL::ComPtr<IDataObject> CreateFileDropData(const std::vector<std::wstring>& paths);

// 文件拖出会话：创建 OLE 拖放源并执行一次同步拖拽。
// DoDragDrop 在调用线程进入模态循环并会重入分发本线程消息，
// 因此该对象必须在 UI 线程使用，且运行期间窗口状态由调用方守卫。
// 回执分类与原数据确认严格分离：Run 返回后立即恢复界面，
// 移动的原数据确认由调用方在工作线程执行。
class DragOutSession {
public:
    explicit DragOutSession(std::vector<std::wstring> paths);
    ~DragOutSession();

    DragOutSession(const DragOutSession&) = delete;
    DragOutSession& operator=(const DragOutSession&) = delete;

    // drag_offset 为影像内的光标锚点（像素）：null 影像不注入拖拽图。
    // 返回 DoDragDrop 的原始分类结果；Move 只代表目标声明了移动效果。
    DragOutResult Run(const ImageRef& drag_image, POINT drag_offset);

    // 外部中断（锁屏、UAC、Explorer 重启）请求取消：只置位取消标记，
    // 由 OLE 线程在下一次 QueryContinueDrag 收敛为取消；仅限界面线程调用。
    void Cancel();

    // 目标是否声明了"未优化移动完成"：Move 收尾时源端删除义务的判据
    bool MoveAcknowledged() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace gw
