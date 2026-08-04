#pragma once
/// @file TargetEvent.h
/// @brief DAL → 上层事件载荷，描述目标连接/调试状态的每次变化。
///
/// 通过 EventBus 订阅 "dal.event" 主题获取。所有状态变化（连接/暂停/断点/探针丢失等）
/// 统一为本结构的八个事件类型之一。

#include <cstdint>
#include <string>

namespace sixer::dal {

    /// @brief 目标事件载荷，描述目标连接/调试状态的一次变化。
    struct TargetEvent {
        /// @brief 事件类型枚举。
        enum class Type {
            kConnected,      ///< 目标已连接（telnet 握手成功）。
            kDisconnected,   ///< 正常断开连接。
            kHalted,         ///< 目标暂停（halt 命令 / 断点 / 单步完成）。
            kResumed,        ///< 目标恢复运行。
            kBreakpointHit,  ///< 断点命中（pc 指向断点地址）。
            kTraceOverflow,  ///< SWO/ITM 缓冲溢出，部分 trace 数据丢失。
            kProbeLost,      ///< 调试探针丢失（USB 拔线 / 硬件复位）。
            kError,           ///< 一般性错误，detail 含描述。
        };

        /// @brief 事件类型。
        Type type = Type::kError;

        /// @brief 暂停/断点命中时的程序计数器值，其他事件为 0。
        uint64_t pc = 0;

        /// @brief 人类可读的附加描述（错误原因/断点地址等）。
        std::string detail;
    };

} // namespace sixer::dal
