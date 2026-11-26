#include <cstdint>
#include <charconv>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "core/debug/DebugSession.h"
#include "core/debug/VariableMonitor.h"
#include "core/dal/TargetConfig.h"
#include "core/util/ErrorCodes.h"
#include "core/util/Json.h"

namespace {

using sixer::Json;

Json errorResponse(const Json& id, int code, const std::string& message,
                   Json data = {}) {
    Json response{{"jsonrpc", "2.0"}, {"id", id}};
    Json error{{"code", code}, {"message", message}};
    if (!data.is_null()) error["data"] = std::move(data);
    response["error"] = std::move(error);
    return response;
}

Json resultResponse(const Json& id, Json result) {
    return Json{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

Json statusError(const Json& id, const sixer::Error& error) {
    return errorResponse(id, error.code, error.message, error.data);
}

std::string hex(uint64_t value) {
    std::ostringstream out;
    out << "0x" << std::hex << value;
    return out.str();
}

Json snapshotJson(const sixer::debug::VariableSnapshot& snapshot) {
    Json value{{"name", snapshot.variable.name},
               {"address", hex(snapshot.variable.address)},
               {"size", snapshot.variable.size}};
    if (snapshot.hasUnsignedValue) value["value"] = snapshot.unsignedValue;
    else value["hex"] = snapshot.hexValue;
    return value;
}

bool stringParam(const Json& params, const char* name, std::string& out) {
    if (!params.is_object() || !params.contains(name) || !params[name].is_string()) return false;
    out = params[name].get<std::string>();
    return true;
}

bool uintParam(const Json& params, const char* name, uint64_t& out) {
    if (!params.is_object() || !params.contains(name) || !params[name].is_number_unsigned()) return false;
    out = params[name].get<uint64_t>();
    return true;
}

bool addressParam(const Json& params, const char* name, uint64_t& out) {
    if (!params.is_object() || !params.contains(name)) return false;
    const auto& value = params[name];
    if (value.is_number_unsigned()) {
        out = value.get<uint64_t>();
        return true;
    }
    if (!value.is_string()) return false;
    const auto text = value.get<std::string>();
    if (text.empty()) return false;
    const bool isHex = text.size() > 2 && text[0] == '0' &&
                       (text[1] == 'x' || text[1] == 'X');
    const char* begin = text.data() + (isHex ? 2 : 0);
    const char* end = text.data() + text.size();
    if (begin == end) return false;
    const auto [next, error] = std::from_chars(begin, end, out, isHex ? 16 : 10);
    return error == std::errc{} && next == end;
}

Json dispatch(const Json& request, sixer::debug::DebugSession& session,
              std::unique_ptr<sixer::debug::VariableMonitor>& monitor) {
    const Json id = request.contains("id") ? request["id"] : Json(nullptr);
    if (!request.is_object() || request.value("jsonrpc", "") != "2.0" ||
        !request.contains("method") || !request["method"].is_string())
        return errorResponse(id, sixer::kRpcInvalidRequest, "invalid JSON-RPC request");
    const std::string method = request["method"].get<std::string>();
    const Json params = request.contains("params") ? request["params"] : Json::object();

    if (method == "target.attach") {
        std::string openocd, elf;
        if (!stringParam(params, "openocd", openocd))
            return errorResponse(id, sixer::kRpcInvalidParams, "openocd is required");
        if (params.contains("elf") && !stringParam(params, "elf", elf))
            return errorResponse(id, sixer::kRpcInvalidParams, "elf must be a string");
        sixer::dal::TargetConfig config;
        config.executable = openocd;
        uint64_t port = 0;
        if (params.contains("telnetPort")) {
            if (!uintParam(params, "telnetPort", port) || port == 0 || port > 65535)
                return errorResponse(id, sixer::kRpcInvalidParams, "invalid telnetPort");
            config.telnet_port = static_cast<uint16_t>(port);
        }
        if (params.contains("gdbPort")) {
            if (!uintParam(params, "gdbPort", port) || port == 0 || port > 65535)
                return errorResponse(id, sixer::kRpcInvalidParams, "invalid gdbPort");
            config.gdb_port = static_cast<uint16_t>(port);
        }
        if (params.contains("configs")) {
            if (!params["configs"].is_array())
                return errorResponse(id, sixer::kRpcInvalidParams, "configs must be an array");
            for (const auto& configFile : params["configs"]) {
                if (!configFile.is_string())
                    return errorResponse(id, sixer::kRpcInvalidParams, "config file must be a string");
                config.openocd_args.push_back("-f");
                config.openocd_args.push_back(configFile.get<std::string>());
            }
        }
        if (auto status = session.attach(config); !status) return statusError(id, status.GetError());
        monitor = std::make_unique<sixer::debug::VariableMonitor>(session);
        if (params.contains("elf")) {
            if (auto status = monitor->loadElf(elf); !status) {
                monitor.reset();
                session.detach();
                return statusError(id, status.GetError());
            }
        }
        return resultResponse(id, Json{{"state", "running"}});
    }
    if (method == "target.detach") {
        if (auto status = session.detach(); !status) return statusError(id, status.GetError());
        monitor.reset();
        return resultResponse(id, Json{{"state", "detached"}});
    }
    if (method == "target.status") {
        const auto state = session.state();
        const char* name = "error";
        if (state == sixer::debug::SessionState::Detached) name = "detached";
        else if (state == sixer::debug::SessionState::Connecting) name = "connecting";
        else if (state == sixer::debug::SessionState::Running) name = "running";
        else if (state == sixer::debug::SessionState::Halted) name = "halted";
        else if (state == sixer::debug::SessionState::Stepping) name = "stepping";
        return resultResponse(id, Json{{"state", name}, {"pc", hex(session.pc())}});
    }
    if (method == "target.identify") {
        if (session.state() == sixer::debug::SessionState::Detached)
            return errorResponse(id, sixer::kErrTargetNotConnected, "Not attached");
        Json result{{"target", ""}, {"dap", ""}, {"adapter", ""}, {"raw", ""}};
        const std::vector<std::string> commands{"targets", "dap info", "adapter driver", "flash banks"};
        for (const auto& command : commands) {
            const auto response = session.executeCommand(command);
            if (!response) {
                result["raw"] = result["raw"].get<std::string>() + command + ": " + response.GetError().message + "\n";
                continue;
            }
            const auto& telnet = response.Value();
            const std::string text = telnet.output.empty() ? telnet.error_text : telnet.output;
            result["raw"] = result["raw"].get<std::string>() + "$ " + command + "\n" + text + "\n";
            if (command == "targets") result["target"] = text;
            else if (command == "dap info") result["dap"] = text;
            else if (command == "adapter driver") result["adapter"] = text;
        }
        return resultResponse(id, std::move(result));
    }
    if (method == "target.halt" || method == "target.run" || method == "target.step") {
        sixer::Status status = sixer::Status::Ok();
        if (method == "target.halt") status = session.halt();
        else if (method == "target.run") status = session.run();
        else status = session.step(sixer::debug::StepMode::Into);
        if (!status) return statusError(id, status.GetError());
        return resultResponse(id, Json{{"state", method == "target.run" ? "running" : "halted"}});
    }
    if (method == "reg.read") {
        const auto result = session.readRegisters();
        if (!result) return statusError(id, result.GetError());
        Json registers = Json::array();
        for (const auto& reg : result.Value().regs)
            registers.push_back(Json{{"name", reg.name}, {"width", reg.width}, {"value", hex(reg.value)}});
        return resultResponse(id, Json{{"architecture", result.Value().arch.isa},
                                       {"registers", std::move(registers)}});
    }
    if (method == "reg.write") {
        std::string name;
        uint64_t value = 0;
        if (!stringParam(params, "name", name) || !addressParam(params, "value", value))
            return errorResponse(id, sixer::kRpcInvalidParams, "name and value are required");
        if (auto status = session.writeRegister(name, value); !status)
            return statusError(id, status.GetError());
        return resultResponse(id, Json{{"name", name}, {"value", hex(value)}});
    }
    if (method == "mem.read") {
        uint64_t address = 0, length = 0;
        if (!addressParam(params, "address", address) || !uintParam(params, "length", length) ||
            length == 0 || length > 4096)
            return errorResponse(id, sixer::kRpcInvalidParams, "address and length (1-4096) are required");
        const auto result = session.readMemory(address, static_cast<size_t>(length));
        if (!result) return statusError(id, result.GetError());
        std::ostringstream bytes;
        for (const auto byte : result.Value())
            bytes << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
        return resultResponse(id, Json{{"address", hex(address)}, {"hex", bytes.str()}});
    }
    if (method == "bp.list") {
        const auto result = session.listBreakpoints();
        if (!result) return statusError(id, result.GetError());
        Json breakpoints = Json::array();
        for (const auto& bp : result.Value()) {
            const char* kind = "software";
            if (bp.kind == sixer::debug::BreakpointKind::Hardware) kind = "hardware";
            else if (bp.kind == sixer::debug::BreakpointKind::ReadWatch) kind = "read";
            else if (bp.kind == sixer::debug::BreakpointKind::WriteWatch) kind = "write";
            breakpoints.push_back(Json{{"id", bp.id}, {"address", hex(bp.addr)},
                                       {"kind", kind}, {"enabled", bp.enabled}});
        }
        return resultResponse(id, Json{{"breakpoints", std::move(breakpoints)}});
    }
    if (method == "bp.add") {
        uint64_t address = 0;
        std::string kind = "software";
        if (!addressParam(params, "address", address))
            return errorResponse(id, sixer::kRpcInvalidParams, "address is required");
        if (params.contains("kind") && !stringParam(params, "kind", kind))
            return errorResponse(id, sixer::kRpcInvalidParams, "invalid kind");
        auto bpKind = sixer::debug::BreakpointKind::Software;
        if (kind == "hardware") bpKind = sixer::debug::BreakpointKind::Hardware;
        else if (kind == "read") bpKind = sixer::debug::BreakpointKind::ReadWatch;
        else if (kind == "write") bpKind = sixer::debug::BreakpointKind::WriteWatch;
        else if (kind != "software")
            return errorResponse(id, sixer::kRpcInvalidParams, "invalid kind");
        const auto result = session.addBreakpoint(address, bpKind);
        if (!result) return statusError(id, result.GetError());
        return resultResponse(id, Json{{"id", result.Value()}});
    }
    if (method == "bp.remove" || method == "bp.enable") {
        std::string bpId;
        if (!stringParam(params, "id", bpId))
            return errorResponse(id, sixer::kRpcInvalidParams, "id is required");
        sixer::Status status = sixer::Status::Ok();
        if (method == "bp.remove") status = session.removeBreakpoint(bpId);
        else if (params.is_object() && params.contains("enabled") && params["enabled"].is_boolean())
            status = session.setBreakpointEnabled(bpId, params["enabled"].get<bool>());
        else return errorResponse(id, sixer::kRpcInvalidParams, "enabled is required");
        if (!status) return statusError(id, status.GetError());
        return resultResponse(id, Json{{"id", bpId}});
    }
    if (method == "debug.variables") {
        if (!monitor) return errorResponse(id, sixer::kErrTargetNotConnected, "target is not attached");
        Json variables = Json::array();
        for (const auto& variable : monitor->listVariables())
            variables.push_back(Json{{"name", variable.name}, {"address", hex(variable.address)}, {"size", variable.size}});
        return resultResponse(id, Json{{"variables", std::move(variables)}});
    }
    if (method == "watch.add" || method == "watch.remove") {
        if (!monitor) return errorResponse(id, sixer::kErrTargetNotConnected, "target is not attached");
        std::string name;
        if (!stringParam(params, "name", name))
            return errorResponse(id, sixer::kRpcInvalidParams, "name is required");
        const auto status = method == "watch.add" ? monitor->watch(name) : monitor->unwatch(name);
        if (!status) return statusError(id, status.GetError());
        return resultResponse(id, Json{{"name", name}});
    }
    if (method == "watch.refresh") {
        if (!monitor) return errorResponse(id, sixer::kErrTargetNotConnected, "target is not attached");
        const auto snapshots = monitor->refresh();
        if (!snapshots) return statusError(id, snapshots.GetError());
        Json values = Json::array();
        for (const auto& snapshot : snapshots.Value()) values.push_back(snapshotJson(snapshot));
        return resultResponse(id, Json{{"variables", std::move(values)}});
    }
    return errorResponse(id, sixer::kRpcMethodNotFound, "method not found");
}

}  // namespace

int main() {
    sixer::debug::DebugSession session;
    std::unique_ptr<sixer::debug::VariableMonitor> monitor;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        Json request = Json::parse(line, nullptr, false);
        Json response;
        if (request.is_discarded())
            response = errorResponse(Json(nullptr), sixer::kRpcParseError, "invalid JSON");
        else
            response = dispatch(request, session, monitor);
        std::cout << response.dump() << '\n' << std::flush;
    }
    if (monitor) monitor->StopAutoRefresh();
    session.detach();
    return 0;
}
