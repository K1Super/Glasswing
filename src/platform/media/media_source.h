#pragma once

// 媒体来源解析：把 SMTC 的 AUMID 折算成可读来源名，并统一次级信息回退链。
// 全部为纯函数，不访问外壳、注册表或网络，便于单测覆盖。
#include <string>

namespace gw {

// 来源应用展示名：命中内置映射返回本地化名称；未知来源按包族名规则清理
// （去应用标识、去发布者哈希、取末段、去 .exe）。空输入返回空串。
std::wstring MediaSourceDisplayName(const std::wstring& app_user_model_id);

// 次级信息回退链：歌手 → 来源应用展示名 → 系统媒体。
// 网页播放器通常不提供歌手，此时展示真实来源比占位文案更有信息量。
std::wstring MediaSecondaryLabel(const std::wstring& artist,
                                 const std::wstring& app_user_model_id);

}  // namespace gw
