#pragma once

#include <windows.h>

namespace gw::msg {

// 应用内消息编号空间：所有窗口与后台服务只通过该头文件约定通道。
inline constexpr UINT kFrameTick = WM_APP + 108;
inline constexpr UINT kCatalogSnapshot = WM_APP + 204;
inline constexpr UINT kMediaSnapshot = WM_APP + 205;
inline constexpr UINT kClipboardChanged = WM_APP + 206;
inline constexpr UINT kImagesReady = WM_APP + 207;
inline constexpr UINT kPinDropReady = WM_APP + 208;
inline constexpr UINT kTrayCallback = WM_APP + 210;
inline constexpr UINT kOpenIsland = WM_APP + 211;
inline constexpr UINT kFileStatusReady = WM_APP + 212;
// 前台窗口变化：系统事件回调投递到宿主线程，任务栏据此更新激活指示
inline constexpr UINT kForegroundChanged = WM_APP + 213;
// 窗口生命周期事件：创建、销毁、显示、隐藏、cloak 与标题变化驱动目录刷新
inline constexpr UINT kCatalogInvalidated = WM_APP + 216;
// 剪贴板写回完成：携带真实成功/失败结果，界面据此给出真实反馈
inline constexpr UINT kClipboardCopyDone = WM_APP + 214;
// 截图库变化：新截图入库、缩略图解码完成、复制回写完成
inline constexpr UINT kScreenshotsChanged = WM_APP + 215;
// 环境光采样完成：工作线程只投递无参数信号，结果由 UI 线程取走
// 全局按压事件：wparam 为事件序号，坐标由观察者按序号回读，界面线程只做裁决
inline constexpr UINT kPointerPress = WM_APP + 218;
// 全局按压观察安装结果：wparam 为 1 表示已安装、0 表示安装失败
inline constexpr UINT kPointerReady = WM_APP + 219;
// 拖出移动收尾完成：工作线程确认原数据状态后回投，界面线程移除条目并反馈
inline constexpr UINT kStagingMoveDone = WM_APP + 220;
// 全局键盘：低级钩子只投递按键，分发留在界面线程，避免钩子回调触碰窗口状态
inline constexpr UINT kGlobalKey = WM_APP + 225;
// 沉浸场景快照更新：探测工作线程只投递信号，界面线程读取最新快照协调抑制
inline constexpr UINT kImmersiveChanged = WM_APP + 221;
// 外壳环境快照更新：采集线程发布新的主屏/工作区/DPI/任务栏快照后通知宿主窗口
inline constexpr UINT kEnvironmentChanged = WM_APP + 222;
// 系统媒体会话事件：工作线程只投递信号，界面线程按合并窗口触发刷新。
// wparam 承载事件种类（完整事件 / 传输态事件），编码由媒体订阅策略头统一约定。
inline constexpr UINT kMediaEvent = WM_APP + 223;
// 媒体服务自愈请求：订阅或封面未就绪时由工作线程提出，wparam 为建议延迟（毫秒）。
// 稳态成功路径不提出该请求，界面线程据此布防一次性定时器，不构成周期轮询。
inline constexpr UINT kMediaRecover = WM_APP + 224;
// 语言切换广播：应用层写完全局语言源后投递给本进程全部顶层窗口，
// 各窗口按当前语言重新测量、重排并重绘；停帧窗口只登记待办，收口后结算
inline constexpr UINT kLanguageChanged = WM_APP + 226;

inline constexpr wchar_t kSingleInstanceMessage[] = L"Glasswing.SingleInstance.OpenIsland";

}  // namespace gw::msg
