#include "GdbRemoteClient.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <utility>

#include "core/util/ErrorCodes.h"

namespace sixer::dal {
namespace {
constexpr uintptr_t kInvalidSocket = static_cast<uintptr_t>(~0);

SOCKET AsSocket(uintptr_t h) { return static_cast<SOCKET>(h); }
uintptr_t AsHandle(SOCKET s) { return static_cast<uintptr_t>(s); }

std::string Hex(uint64_t value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(value));
    return buf;
}

std::string BytesToHex(const uint8_t* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[data[i] >> 4]);
        out.push_back(kHex[data[i] & 0xf]);
    }
    return out;
}

uint8_t HexDigit(char c) {
    if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(c - 'A' + 10);
    return 0xff;
}

std::vector<uint8_t> HexToBytes(std::string_view text) {
    if (text.size() % 2 != 0) return {};
    std::vector<uint8_t> out(text.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) {
        const auto hi = HexDigit(text[i * 2]);
        const auto lo = HexDigit(text[i * 2 + 1]);
        if (hi == 0xff || lo == 0xff) return {};
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return out;
}

std::string Packet(std::string_view payload) {
    unsigned sum = 0;
    for (const unsigned char c : payload) sum = (sum + c) & 0xff;
    char checksum[3];
    std::snprintf(checksum, sizeof(checksum), "%02x", sum);
    return "$" + std::string(payload) + "#" + checksum;
}

int BreakpointPacketType(Breakpoint::Kind kind) {
    // GDB RSP: Z0 software, Z1 hardware, Z2 write-watch, Z3 read-watch.
    switch (kind) {
    case Breakpoint::Kind::kSoftware:
        return 0;
    case Breakpoint::Kind::kHardware:
        return 1;
    case Breakpoint::Kind::kReadWatch:
        return 3;
    case Breakpoint::Kind::kWriteWatch:
        return 2;
    }
    return -1;
}

} // namespace

GdbRemoteClient::GdbRemoteClient(TargetConfig cfg) : cfg_(std::move(cfg)) {}
GdbRemoteClient::~GdbRemoteClient() { Disconnect(); }

Status GdbRemoteClient::Connect() {
    std::lock_guard lock(mutex_);
    return ConnectLocked();
}

Status GdbRemoteClient::ConnectLocked() {
    if (sock_ != kInvalidSocket) return Status::Ok();
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return Status::Fail(kErrOpenocdStart, "WSAStartup failed");
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        WSACleanup();
        return Status::Fail(kErrOpenocdStart, "GDB socket creation failed");
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg_.gdb_port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(sock);
        WSACleanup();
        return Status::Fail(kErrOpenocdStart, "GDB connection failed", {{"port", cfg_.gdb_port}});
    }
    const DWORD timeout = static_cast<DWORD>(std::max<int64_t>(1, cfg_.cmd_timeout.count()));
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    sock_ = AsHandle(sock);
    return Status::Ok();
}

void GdbRemoteClient::CloseSocket() {
    if (sock_ == kInvalidSocket) return;
    closesocket(AsSocket(sock_));
    sock_ = kInvalidSocket;
    WSACleanup();
}

void GdbRemoteClient::Disconnect() {
    std::lock_guard lock(mutex_);
    CloseSocket();
}

bool GdbRemoteClient::IsConnected() const {
    std::lock_guard lock(mutex_);
    return sock_ != kInvalidSocket;
}

Status GdbRemoteClient::SendAll(const std::string& bytes) {
    size_t sent = 0;
    while (sent < bytes.size()) {
        const int n = send(AsSocket(sock_), bytes.data() + sent,
                           static_cast<int>(bytes.size() - sent), 0);
        if (n <= 0) return Status::Fail(kErrProbeLost, "GDB send failed");
        sent += static_cast<size_t>(n);
    }
    return Status::Ok();
}

Result<std::string> GdbRemoteClient::ReadPacket() {
    char c = 0;
    while (true) {
        const int n = recv(AsSocket(sock_), &c, 1, 0);
        if (n <= 0) return Result<std::string>::Fail(kErrTimeout, "GDB response timeout");
        if (c == '$') break;
    }
    std::string payload;
    unsigned sum = 0;
    while (true) {
        const int n = recv(AsSocket(sock_), &c, 1, 0);
        if (n <= 0) return Result<std::string>::Fail(kErrTimeout, "GDB response truncated");
        if (c == '#') break;
        sum = (sum + static_cast<unsigned char>(c)) & 0xff;
        payload.push_back(c);
    }
    char checksum[2];
    if (recv(AsSocket(sock_), checksum, 2, MSG_WAITALL) != 2)
        return Result<std::string>::Fail(kErrTimeout, "GDB checksum missing");
    const auto hi = HexDigit(checksum[0]);
    const auto lo = HexDigit(checksum[1]);
    if (hi == 0xff || lo == 0xff || static_cast<unsigned>((hi << 4) | lo) != sum)
        return Result<std::string>::Fail(kErrProbeLost, "GDB packet checksum mismatch");
    const char ack = '+';
    (void)send(AsSocket(sock_), &ack, 1, 0);
    return Result<std::string>::Ok(std::move(payload));
}

Result<std::string> GdbRemoteClient::Exchange(std::string_view payload) {
    auto sent = SendAll(Packet(payload));
    if (!sent) return Result<std::string>::Fail(sent.GetError());
    char ack = 0;
    if (recv(AsSocket(sock_), &ack, 1, 0) != 1)
        return Result<std::string>::Fail(kErrTimeout, "GDB acknowledgement timeout");
    if (ack == '-') {
        if (!SendAll(Packet(payload)))
            return Result<std::string>::Fail(kErrProbeLost, "GDB packet resend failed");
        if (recv(AsSocket(sock_), &ack, 1, 0) != 1 || ack != '+')
            return Result<std::string>::Fail(kErrProbeLost, "GDB packet rejected");
    } else if (ack != '+') {
        return Result<std::string>::Fail(kErrProbeLost, "Unexpected GDB acknowledgement");
    }
    return ReadPacket();
}

Result<std::string> GdbRemoteClient::Request(std::string_view payload) {
    std::lock_guard lock(mutex_);
    if (sock_ == kInvalidSocket) {
        auto st = ConnectLocked();
        if (!st) return Result<std::string>::Fail(st.GetError());
    }
    auto result = Exchange(payload);
    if (!result) CloseSocket();
    return result;
}

Result<std::vector<uint8_t>> GdbRemoteClient::ReadMemory(uint64_t addr, size_t len) {
    auto r = Request("m" + Hex(addr) + "," + Hex(len));
    if (!r) return Result<std::vector<uint8_t>>::Fail(r.GetError());
    if (!r.Value().empty() && r.Value()[0] == 'E')
        return Result<std::vector<uint8_t>>::Fail(kErrMemOutOfRange, "GDB memory read failed", {{"reply", r.Value()}});
    auto bytes = HexToBytes(r.Value());
    if (bytes.size() != len)
        return Result<std::vector<uint8_t>>::Fail(kErrProbeLost, "GDB returned unexpected memory length");
    return Result<std::vector<uint8_t>>::Ok(std::move(bytes));
}

Status GdbRemoteClient::WriteMemory(uint64_t addr, const uint8_t* data, size_t len) {
    if (len != 0 && data == nullptr) return Status::Fail(kErrInvalidParams, "WriteMemory data is null");
    auto r = Request("M" + Hex(addr) + "," + Hex(len) + ":" + BytesToHex(data, len));
    if (!r) return Status::Fail(r.GetError());
    if (r.Value() != "OK") return Status::Fail(kErrMemOutOfRange, "GDB memory write failed", {{"reply", r.Value()}});
    return Status::Ok();
}

Result<RegisterBank> GdbRemoteClient::ReadRegisters() {
    auto r = Request("g");
    if (!r) return Result<RegisterBank>::Fail(r.GetError());
    auto bytes = HexToBytes(r.Value());
    if (bytes.empty() || bytes.size() % 4 != 0)
        return Result<RegisterBank>::Fail(kErrProbeLost, "Invalid GDB register payload");
    static const std::array<const char*, 17> names = {"r0","r1","r2","r3","r4","r5","r6","r7","r8","r9","r10","r11","r12","sp","lr","pc","xpsr"};
    RegisterBank bank;
    bank.arch = ArchInfo{"cortex-m", 4, {}};
    for (size_t i = 0; i < bytes.size() / 4; ++i) {
        uint64_t value = bytes[i * 4] | (uint64_t(bytes[i * 4 + 1]) << 8) |
                         (uint64_t(bytes[i * 4 + 2]) << 16) | (uint64_t(bytes[i * 4 + 3]) << 24);
        const std::string name = i < names.size() ? names[i] : "r" + std::to_string(i);
        bank.arch.core_regs.push_back(name);
        bank.regs.push_back(Register{name, 32, value});
    }
    return Result<RegisterBank>::Ok(std::move(bank));
}

Status GdbRemoteClient::WriteRegister(std::string_view name, uint64_t value) {
    static const std::array<std::string_view, 17> names = {"r0","r1","r2","r3","r4","r5","r6","r7","r8","r9","r10","r11","r12","sp","lr","pc","xpsr"};
    auto it = std::find(names.begin(), names.end(), name);
    if (it == names.end()) return Status::Fail(kErrInvalidParams, "Unknown Cortex-M register", {{"name", name}});
    std::array<uint8_t, 4> bytes{uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)};
    auto r = Request("P" + Hex(static_cast<uint64_t>(it - names.begin())) + "=" + BytesToHex(bytes.data(), bytes.size()));
    if (!r) return Status::Fail(r.GetError());
    return r.Value() == "OK" ? Status::Ok() : Status::Fail(kErrInvalidParams, "GDB register write failed", {{"reply", r.Value()}});
}

Status GdbRemoteClient::SetBreakpoint(const Breakpoint& bp) {
    const int type = BreakpointPacketType(bp.kind);
    if (type < 0) return Status::Fail(kErrInvalidParams, "Unsupported breakpoint kind");
    auto r = Request("Z" + std::to_string(type) + "," + Hex(bp.addr) + "," + Hex(bp.length));
    if (!r) return Status::Fail(r.GetError());
    return r.Value() == "OK" ? Status::Ok() : Status::Fail(kErrInvalidParams, "GDB breakpoint insertion failed", {{"reply", r.Value()}});
}

Status GdbRemoteClient::ClearBreakpoint(const Breakpoint& bp) {
    const int type = BreakpointPacketType(bp.kind);
    if (type < 0) return Status::Fail(kErrInvalidParams, "Unsupported breakpoint kind");
    auto r = Request("z" + std::to_string(type) + "," + Hex(bp.addr) + "," + Hex(bp.length));
    if (!r) return Status::Fail(r.GetError());
    return r.Value() == "OK" ? Status::Ok() : Status::Fail(kErrInvalidParams, "GDB breakpoint removal failed", {{"reply", r.Value()}});
}

} // namespace sixer::dal
#else
#error "GdbRemoteClient: only Windows (Win32) is currently supported."
#endif
