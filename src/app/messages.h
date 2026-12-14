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

inline constexpr wchar_t kSingleInstanceMessage[] = L"Glasswing.SingleInstance.OpenIsland";

}  // namespace gw::msg
