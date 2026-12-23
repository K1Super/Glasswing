#pragma once

// 存储可写性闸门：所有行式存储共用同一套六态判定。
// - Missing：首次运行，可写，索引未就绪。
// - Empty/Oversize：保留原文件副本后允许重建，索引未就绪。
// - Corrupt：解析失败；备份成功才允许写，备份失败进入不可写。
// - Unreadable：读取失败或被独占；禁止写入。
// - Ok：内容可解析；再探测当前进程能否替换目标文件。
#include "platform/storage/store_format.h"

#include <functional>
#include <string>
#include <vector>

namespace gw::store {

struct StoreLoad {
    ReadStatus status{ReadStatus::Missing};
    bool writable{true};
    bool index_ok{false};
    std::vector<std::wstring> lines;
};

// 解析校验：返回 false 表示内容格式损坏，调用方按 Corrupt 处理。
using StoreValidator = std::function<bool(const std::vector<std::wstring>&)>;

// 统一判定入口：读取、分类、备份与写权限探测都在这里完成。
StoreLoad LoadStore(const std::wstring& root, const std::wstring& path,
                    const StoreValidator& validator);

// 单文件写权限探测：只检查当前进程能否打开目标写入，不创建或修改文件。
bool StoreWritable(const std::wstring& path);

// 库内文件删除的唯一入口：名字不合法或越出库根时拒绝。
bool SafeDelete(const std::wstring& root, const std::wstring& name);

}  // namespace gw::store
