#include "MockGdbServer.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>

namespace sixer::testing {
namespace {
constexpr uintptr_t kInvalidSocket = static_cast<uintptr_t>(~0);
SOCKET AsSocket(uintptr_t value) { return static_cast<SOCKET>(value); }
uintptr_t AsHandle(SOCKET value) { return static_cast<uintptr_t>(value); }

uint8_t Hex(char c) {
    if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(c - 'A' + 10);
    return 0xff;
}

std::string HexBytes(const uint8_t* data, size_t len) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0xf]);
    }
    return out;
}

bool ParseHex(std::string_view text, uint64_t& value) {
    if (text.empty()) return false;
    value = 0;
    for (char c : text) {
        const auto digit = Hex(c);
        if (digit == 0xff || value > (std::numeric_limits<uint64_t>::max() >> 4)) return false;
        value = (value << 4) | digit;
    }
    return true;
}

bool SendAll(SOCKET socket, const std::string& bytes) {
    size_t offset = 0;
    while (offset < bytes.size()) {
        const int sent = send(socket, bytes.data() + offset,
                              static_cast<int>(bytes.size() - offset), 0);
        if (sent <= 0) return false;
        offset += static_cast<size_t>(sent);
    }
    return true;
}
} // namespace

MockGdbServer::MockGdbServer() : memory_(256, 0), registers_(17, 0) {
    for (size_t i = 0; i < memory_.size(); ++i) memory_[i] = static_cast<uint8_t>(i);
    for (size_t i = 0; i < registers_.size(); ++i) registers_[i] = static_cast<uint32_t>(0x1000 + i);
}

MockGdbServer::~MockGdbServer() { Stop(); }

bool MockGdbServer::Start(uint16_t port) {
    if (running_.exchange(true)) return false;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { running_ = false; return false; }
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) { WSACleanup(); running_ = false; return false; }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int reuse = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(listener, 4) == SOCKET_ERROR) {
        closesocket(listener); WSACleanup(); running_ = false; return false;
    }
    listener_ = AsHandle(listener);
    accept_thread_ = std::thread(&MockGdbServer::AcceptLoop, this);
    return true;
}

void MockGdbServer::Stop() {
    if (!running_.exchange(false)) return;
    if (listener_ != kInvalidSocket) {
        shutdown(AsSocket(listener_), SD_BOTH);
        closesocket(AsSocket(listener_));
        listener_ = kInvalidSocket;
    }
    {
        std::lock_guard lock(mutex_);
        for (const auto client : clients_) shutdown(AsSocket(client), SD_BOTH);
    }
    if (accept_thread_.joinable()) accept_thread_.join();
    std::vector<std::thread> threads;
    {
        std::lock_guard lock(mutex_);
        threads.swap(client_threads_);
        clients_.clear();
    }
    for (auto& thread : threads) if (thread.joinable()) thread.join();
    WSACleanup();
}

bool MockGdbServer::IsRunning() const { return running_; }

void MockGdbServer::AcceptLoop() {
    while (running_) {
        SOCKET client = accept(AsSocket(listener_), nullptr, nullptr);
        if (client == INVALID_SOCKET) break;
        std::lock_guard lock(mutex_);
        if (!running_) { closesocket(client); break; }
        clients_.push_back(AsHandle(client));
        client_threads_.emplace_back(&MockGdbServer::HandleClient, this, AsHandle(client));
    }
}

void MockGdbServer::HandleClient(uintptr_t handle) {
    SOCKET client = AsSocket(handle);
    char byte = 0;
    while (running_) {
        if (recv(client, &byte, 1, 0) != 1) break;
        if (byte != '$') continue;
        std::string payload;
        unsigned sum = 0;
        while (recv(client, &byte, 1, 0) == 1 && byte != '#') {
            payload.push_back(byte);
            sum = (sum + static_cast<unsigned char>(byte)) & 0xff;
        }
        char checksum[2];
        if (recv(client, checksum, 2, MSG_WAITALL) != 2) break;
        const auto hi = Hex(checksum[0]);
        const auto lo = Hex(checksum[1]);
        if (hi == 0xff || lo == 0xff || static_cast<unsigned>((hi << 4) | lo) != sum) {
            send(client, "-", 1, 0);
            continue;
        }
        send(client, "+", 1, 0);
        if (!SendAll(client, Packet(HandlePacket(payload)))) break;
    }
    closesocket(client);
    std::lock_guard lock(mutex_);
    clients_.erase(std::remove(clients_.begin(), clients_.end(), handle), clients_.end());
}

std::string MockGdbServer::Packet(const std::string& payload) {
    unsigned sum = 0;
    for (unsigned char c : payload) sum = (sum + c) & 0xff;
    char checksum[3];
    std::snprintf(checksum, sizeof(checksum), "%02x", sum);
    return "$" + payload + "#" + checksum;
}

std::string MockGdbServer::HandlePacket(const std::string& payload) {
    std::lock_guard lock(mutex_);
    if (payload.empty()) return "E01";
    if (payload == "g") {
        std::string result;
        for (uint32_t value : registers_) {
            const std::array<uint8_t, 4> bytes{uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)};
            result += HexBytes(bytes.data(), bytes.size());
        }
        return result;
    }
    if (payload.rfind("P", 0) == 0) {
        const auto equal = payload.find('=');
        if (equal == std::string::npos) return "E01";
        uint64_t parsed_index = 0;
        uint64_t value = 0;
        if (!ParseHex(payload.substr(1, equal - 1), parsed_index) ||
            !ParseHex(payload.substr(equal + 1), value) ||
            parsed_index >= registers_.size() || equal + 9 != payload.size()) return "E01";
        const size_t index = static_cast<size_t>(parsed_index);
        registers_[index] = static_cast<uint32_t>(value);
        return "OK";
    }
    if (payload.rfind("m", 0) == 0 || payload.rfind("M", 0) == 0) {
        const auto comma = payload.find(',');
        if (comma == std::string::npos) return "E01";
        const auto colon = payload.find(':');
        const auto len_end = colon == std::string::npos ? payload.size() : colon;
        uint64_t parsed_addr = 0;
        uint64_t parsed_len = 0;
        if (!ParseHex(payload.substr(1, comma - 1), parsed_addr) ||
            !ParseHex(payload.substr(comma + 1, len_end - comma - 1), parsed_len) ||
            parsed_addr > memory_.size() || parsed_len > memory_.size() - parsed_addr) return "E02";
        const auto addr = static_cast<size_t>(parsed_addr);
        const auto len = static_cast<size_t>(parsed_len);
        if (payload[0] == 'm') return HexBytes(memory_.data() + addr, len);
        if (colon == std::string::npos || payload.size() != colon + 1 + len * 2) return "E01";
        for (size_t i = 0; i < len; ++i) {
            uint64_t value = 0;
            if (!ParseHex(payload.substr(colon + 1 + i * 2, 2), value)) return "E01";
            memory_[addr + i] = static_cast<uint8_t>(value);
        }
        return "OK";
    }
    if ((payload[0] == 'Z' || payload[0] == 'z') && payload.size() > 1) {
        if (payload[0] == 'Z') breakpoints_.push_back(payload);
        else breakpoints_.erase(std::remove(breakpoints_.begin(), breakpoints_.end(), payload.substr(1)), breakpoints_.end());
        return "OK";
    }
    return "";
}

} // namespace sixer::testing
#else
#error "MockGdbServer is currently Windows-only."
#endif
