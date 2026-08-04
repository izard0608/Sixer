#pragma once
/// @file ErrorCodes.h
/// @brief 全项目统一错误码常量定义。
///
/// 负值按区间分类：-1xxx 传输/DAL、-2xxx 目标、-3xxx 烧写、-4xxx Trace/Profiler、
/// -5xxx 服务/安全、-6xxx 内部。-32700..-32600 保留给 JSON-RPC 2.0 标准错误。

namespace sixer {

    // ========================================================================
    //  JSON-RPC 2.0 标准错误（-32700..-32600）
    // ========================================================================

    /// @brief JSON-RPC 解析错误：请求体不是合法 JSON。
    inline constexpr int kRpcParseError = -32700;
    /// @brief 无效 JSON-RPC 请求：缺少必要字段或结构不合法。
    inline constexpr int kRpcInvalidRequest = -32600;
    /// @brief 请求的方法名未注册。
    inline constexpr int kRpcMethodNotFound = -32601;
    /// @brief 方法参数类型/数量不匹配。
    inline constexpr int kRpcInvalidParams = -32602;
    /// @brief 服务端内部错误（兜底，不应长期出现）。
    inline constexpr int kRpcInternalError = -32603;

    // ========================================================================
    //  -1xxx  传输 / DAL 层
    // ========================================================================

    /// @brief OpenOCD 子进程启动失败：可执行文件不存在、权限不足或端口冲突。
    inline constexpr int kErrOpenocdStart = -1001;
    /// @brief 命令或连接超时：OpenOCD 在配置时间内未响应 telnet/RDP 命令。
    inline constexpr int kErrTimeout = -1002;
    /// @brief OpenOCD 子进程异常崩溃。
    inline constexpr int kErrProcessCrash = -1003;
    /// @brief 调试探针丢失：USB 拔线或硬件复位导致 ST-Link/J-Link 断连。
    inline constexpr int kErrProbeLost = -1004;

    // ========================================================================
    //  -2xxx  目标设备
    // ========================================================================

    /// @brief 目标未连接：调用了需要活跃连接的操作（halt/resume/读写内存等）。
    inline constexpr int kErrTargetNotConnected = -2001;
    /// @brief 目标未处于 Halted 状态：需要先 halt 才能读写寄存器/内存。
    inline constexpr int kErrNotHalted = -2002;
    /// @brief 调试口忙：烧写期间持有的独占锁阻止了并发调试/trace 操作。
    inline constexpr int kErrTargetBusy = -2003;
    /// @brief 内存地址越界：读写的地址范围超出目标可寻址空间。
    inline constexpr int kErrMemOutOfRange = -2004;

    // ========================================================================
    //  -3xxx  烧写
    // ========================================================================

    /// @brief 镜像文件无效：ELF/HEX/BIN 无法解析或格式损坏。
    inline constexpr int kErrImageInvalid = -3001;
    /// @brief 校验失败：烧写后读取比对不一致，data 中携带扇区号与期望/实际值。
    inline constexpr int kErrVerifyMismatch = -3002;
    /// @brief 写入失败：Flash 擦除或写入命令返回错误。
    inline constexpr int kErrWriteFailed = -3003;
    /// @brief 操作已被用户取消。
    inline constexpr int kErrCancelled = -3004;

    // ========================================================================
    //  -4xxx  Trace / Profiler
    // ========================================================================

    /// @brief 目标不支持 SWO/ITM trace 功能。
    inline constexpr int kErrTraceUnsupported = -4001;
    /// @brief Trace 缓冲区溢出：SWO 数据流入速度超出消费速度。
    inline constexpr int kErrBufferOverflow = -4002;
    /// @brief 采样被禁止：目标未处于可 halt 状态，无法执行采样。
    inline constexpr int kErrSamplingDenied = -4003;

    // ========================================================================
    //  -5xxx  服务 / 安全
    // ========================================================================

    /// @brief 鉴权失败：Token 缺失、过期或不匹配。
    inline constexpr int kErrAuthFailed = -5001;
    /// @brief 参数校验失败：RPC 方法的必填参数缺失或类型错误。
    inline constexpr int kErrInvalidParams = -5002;
    /// @brief 请求的 RPC 方法未注册到 JsonRpcServer。
    inline constexpr int kErrMethodNotRegistered = -5003;

    // ========================================================================
    //  -6xxx  内部错误
    // ========================================================================

    /// @brief 内部断言失败：代码逻辑矛盾，不应在正常流程中出现。
    inline constexpr int kErrAssertion = -6001;
    /// @brief 功能尚未实现：接口已冻结但模块实现未填充（-6002 stub 机制）。
    inline constexpr int kErrNotImplemented = -6002;

} // namespace sixer
