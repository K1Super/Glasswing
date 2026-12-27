#include "ui/core/window/a11y.h"

#include "base/i18n/strings.h"

#include <algorithm>

namespace gw::a11y {
namespace {

bool HasPattern(const Node& node, Pattern pattern) {
    return std::find(node.patterns.begin(), node.patterns.end(), pattern) != node.patterns.end();
}

}  // namespace

bool ValidNode(const Node& node) {
    if (node.name.empty()) {
        return false;
    }
    switch (node.role) {
        case Role::Panel:
        case Role::Text:
            return true;
        case Role::Tab:
            // 页签是选择型控件：必须可聚焦且声明选择模式
            return node.focusable && HasPattern(node, Pattern::SelectionItem);
        case Role::ListItem:
        case Role::MenuItem:
        case Role::Button:
            // 可操作角色必须声明调用模式；禁用项仍可朗读但不改变这一契约
            return HasPattern(node, Pattern::Invoke);
    }
    return false;
}

Node MakeTabNode(const std::wstring& name, bool selected) {
    Node node;
    node.name = name;
    node.role = Role::Tab;
    node.selected = selected;
    node.focusable = true;
    node.patterns = {Pattern::Invoke, Pattern::SelectionItem};
    return node;
}

Node MakeRowNode(const std::wstring& name, bool selected, bool enabled) {
    Node node;
    node.name = name;
    node.role = Role::ListItem;
    node.selected = selected;
    node.enabled = enabled;
    node.focusable = true;
    node.patterns = {Pattern::Invoke, Pattern::SelectionItem};
    return node;
}

Node MakeMenuItemNode(const std::wstring& label) {
    Node node;
    node.name = label;
    node.role = Role::MenuItem;
    node.focusable = true;
    node.patterns = {Pattern::Invoke};
    return node;
}

Node MakeCloseNode() {
    Node node;
    node.name = i18n::Text(i18n::StringId::A11yClose);
    node.role = Role::Button;
    node.focusable = true;
    node.patterns = {Pattern::Invoke};
    return node;
}

}  // namespace gw::a11y
