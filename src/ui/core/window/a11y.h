#pragma once

// 无障碍描述模型：UIA 的离线可验证交付形式。
// 每个自绘控件以纯数据描述名称、角色、状态、模式与可用操作；
// 描述用例穷举这些数据，Narrator 人工确认不计入门禁（例外 E-02）。
#include "base/window_classes.h"

#include <string>
#include <vector>

namespace gw::a11y {

enum class Role { Panel, Tab, ListItem, MenuItem, Button, Text };
enum class Pattern { Invoke, SelectionItem, ExpandCollapse };

struct Node {
    std::wstring name;
    Role role{Role::Panel};
    bool enabled{true};
    bool selected{false};
    bool focusable{true};
    std::vector<Pattern> patterns;
};

struct Tree {
    std::wstring name;
    Role role{Role::Panel};
    std::vector<Node> children;
};

// 描述完整性：名称非空；页签必须可聚焦且支持选择；可操作角色必须具备调用模式。
bool ValidNode(const Node& node);

// 第一批描述构造器：名称由调用方按当前语言解析后传入。
Node MakeTabNode(const std::wstring& name, bool selected);
Node MakeRowNode(const std::wstring& name, bool selected, bool enabled);
Node MakeMenuItemNode(const std::wstring& label);
// 关闭按钮：名称来自词条表，按当前语言解析。
Node MakeCloseNode();

// 第一批 UIA 接入计划：本批只交付描述与计划清单，尚未注册 WM_GETOBJECT 处理，
// 屏幕阅读器接入由后续批次实现；新增可访问表面必须在此登记并补描述用例。
struct UiaAccessEntry {
    const wchar_t* window_class;
    const wchar_t* objects;
};

inline constexpr UiaAccessEntry kUiaAccessPlan[] = {
    {kIslandClass, L"tabs, list rows"},
    {kMenuClass, L"menu items"},
    {kPreviewClass, L"close"},
};

}  // namespace gw::a11y
