cmake_minimum_required(VERSION 3.20)
project(Sixer LANGUAGES CXX)

# 语言基线 C++20（DEVELOPMENT.md §11.1）；-fno-exceptions -fno-rtti（FRAMEWORK.md §2.2）。
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

find_package(Threads REQUIRED)

# =====================================================================
# 第三方 vendored 依赖（vcpkg manifest 落地后切换为 find_package）
# =====================================================================
set(SIXER_THIRD_PARTY ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

# =====================================================================
# M8 基础设施
# =====================================================================
add_library(sixer_util STATIC
  src/core/util/ErrorCodes.h
  src/core/util/Error.h
  src/core/util/Log.h
  src/core/util/Log.cpp
  src/core/util/EventBus.h
  src/core/util/Json.h
  src/core/util/ThreadPool.h
  src/core/util/Strand.h
)
target_include_directories(sixer_util PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_include_directories(sixer_util SYSTEM PUBLIC ${SIXER_THIRD_PARTY})
# -fno-exceptions -fno-rtti 是全项目编译层红线（FRAMEWORK.md §2.2），PUBLIC 传播给全部消费者。
target_compile_definitions(sixer_util PUBLIC SPDLOG_NO_EXCEPTIONS)
target_compile_options(sixer_util PUBLIC -fno-exceptions -fno-rtti)
target_compile_options(sixer_util PRIVATE -Wall -Wextra -Werror -O2)
target_link_libraries(sixer_util PUBLIC Threads::Threads)

# =====================================================================
# M1 设备抽象层 DAL（依赖 M8 基础设施）
# =====================================================================
add_library(sixer_dal STATIC
  src/core/dal/TargetConfig.h
  src/core/dal/TargetEvent.h
  src/core/dal/RegisterBank.h
  src/core/dal/Breakpoint.h
  src/core/dal/GdbRemoteClient.h
  src/core/dal/GdbRemoteClient.cpp
  src/core/dal/TelnetParser.h
  src/core/dal/TelnetParser.cpp
  src/core/dal/IDebuggerBackend.h
  src/core/dal/OpenOcdProcess.h
  src/core/dal/OpenOcdProcess.cpp
  src/core/dal/OpenOcdAdapter.h
  src/core/dal/OpenOcdAdapter.cpp
  src/core/dal/DeviceController.h
  src/core/dal/DeviceController.cpp
)
target_link_libraries(sixer_dal PUBLIC sixer_util)
target_compile_options(sixer_dal PRIVATE -Wall -Wextra -Werror -O2)
if(WIN32)
  target_link_libraries(sixer_dal PRIVATE ws2_32)
endif()

# =====================================================================
# M7 工程模块（依赖 M1 DAL）
# =====================================================================
add_library(sixer_project STATIC
  src/core/project/ProjectFile.h
  src/core/project/ProjectManager.h
  src/core/project/ProjectManager.cpp
)
target_link_libraries(sixer_project PUBLIC sixer_dal)
target_compile_options(sixer_project PRIVATE -Wall -Wextra -Werror -O2)

# M3 Debug session state machine and breakpoint workflow.
add_library(sixer_debug STATIC
  src/core/debug/DebugSession.h
  src/core/debug/DebugSession.cpp
  src/core/debug/ElfVariableReader.h
  src/core/debug/ElfVariableReader.cpp
  src/core/debug/VariableMonitor.h
  src/core/debug/VariableMonitor.cpp
)
target_link_libraries(sixer_debug PUBLIC sixer_dal)
target_compile_options(sixer_debug PRIVATE -Wall -Wextra -Werror -O2)

# Minimal headless variable watcher. It intentionally has no UI or RPC dependency.
add_executable(sixer_watch src/apps/sixer_watch.cpp)
target_link_libraries(sixer_watch PRIVATE sixer_debug)
target_compile_options(sixer_watch PRIVATE -Wall -Wextra -Werror -O2)

# Minimal headless JSON-RPC endpoint. One JSON-RPC request/response per stdin/stdout line.
add_executable(sixer_rpc src/apps/sixer_rpc.cpp)
target_link_libraries(sixer_rpc PRIVATE sixer_debug)
target_compile_options(sixer_rpc PRIVATE -Wall -Wextra -Werror -O2)

# =====================================================================
# 单元测试（纯逻辑，无需硬件）
# =====================================================================
enable_testing()
foreach(t error json eventbus log pool telnet_parser register_bank openocd_process openocd_adapter device_controller)
  add_executable(test_${t} tests/unit/test_${t}.cpp)
  target_link_libraries(test_${t} PRIVATE sixer_util sixer_dal)
  target_compile_options(test_${t} PRIVATE -Wall -Wextra -Werror -O2)
  add_test(NAME test_${t} COMMAND test_${t})
endforeach()

# project_manager 测试额外依赖 sixer_project
add_executable(test_project_manager tests/unit/test_project_manager.cpp)
target_link_libraries(test_project_manager PRIVATE sixer_util sixer_dal sixer_project)
target_compile_options(test_project_manager PRIVATE -Wall -Wextra -Werror -O2)
add_test(NAME test_project_manager COMMAND test_project_manager)

add_executable(test_debug_session tests/unit/test_debug_session.cpp)
target_link_libraries(test_debug_session PRIVATE sixer_debug)
target_compile_options(test_debug_session PRIVATE -Wall -Wextra -Werror -O2)
add_test(NAME test_debug_session COMMAND test_debug_session)

add_executable(test_variable_monitor tests/unit/test_variable_monitor.cpp)
target_link_libraries(test_variable_monitor PRIVATE sixer_debug)
target_compile_options(test_variable_monitor PRIVATE -Wall -Wextra -Werror -O2)
add_test(NAME test_variable_monitor COMMAND test_variable_monitor)

# MockOpenOCD 测试库（被 mock_openocd / test_mock_openocd / test_dal_telnet 共享）
add_library(mock_openocd_lib STATIC
  tests/mocks/openocd/MockOpenOCD.h
  tests/mocks/openocd/MockOpenOCD.cpp
)
target_include_directories(mock_openocd_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(mock_openocd_lib PRIVATE -Wall -Wextra -Werror -O2)
if(WIN32)
  target_link_libraries(mock_openocd_lib PUBLIC ws2_32)
endif()

# MockOpenOCD 独立可执行文件（测试工具）
add_executable(mock_openocd
  tests/mocks/openocd/main.cpp
)
target_link_libraries(mock_openocd PRIVATE mock_openocd_lib)
target_compile_options(mock_openocd PRIVATE -Wall -Wextra -Werror -O2)

# MockOpenOCD 单元测试
add_executable(test_mock_openocd
  tests/unit/test_mock_openocd.cpp
)
target_link_libraries(test_mock_openocd PRIVATE mock_openocd_lib)
target_compile_options(test_mock_openocd PRIVATE -Wall -Wextra -Werror -O2)
add_test(NAME test_mock_openocd COMMAND test_mock_openocd)

# GDB-RSP mock/integration coverage for the currently implemented DAL packets.
add_library(mock_gdb_lib STATIC
  tests/mocks/gdb/MockGdbServer.h
  tests/mocks/gdb/MockGdbServer.cpp
)
target_include_directories(mock_gdb_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(mock_gdb_lib PRIVATE -Wall -Wextra -Werror -O2)
if(WIN32)
  target_link_libraries(mock_gdb_lib PUBLIC ws2_32)
endif()

add_executable(test_gdb_remote tests/integration/test_gdb_remote.cpp)
target_link_libraries(test_gdb_remote PRIVATE sixer_dal mock_gdb_lib)
target_compile_options(test_gdb_remote PRIVATE -Wall -Wextra -Werror -O2)
add_test(NAME test_gdb_remote COMMAND test_gdb_remote)

# =====================================================================
# 集成测试（S2.6：全链路 DAL + MockOpenOCD）
# ponytail: MinGW --out-implib linker bug; build manually via scripts/run_integration_test.sh
# =====================================================================

# =====================================================================
# 基准（PERFORMANCE.md §4：解析器/EventBus 必须带 benchmark 单测）
# =====================================================================
add_executable(bench_eventbus tests/benchmark/bench_eventbus.cpp)
target_link_libraries(bench_eventbus PRIVATE sixer_util)
target_compile_options(bench_eventbus PRIVATE -Wall -Wextra -Werror -O2)
