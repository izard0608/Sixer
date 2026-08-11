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
# 单元测试（纯逻辑，无需硬件）
# =====================================================================
enable_testing()
foreach(t error json eventbus log pool telnet_parser register_bank openocd_process openocd_adapter device_controller)
  add_executable(test_${t} tests/unit/test_${t}.cpp)
  target_link_libraries(test_${t} PRIVATE sixer_util sixer_dal)
  target_compile_options(test_${t} PRIVATE -Wall -Wextra -Werror -O2)
  add_test(NAME test_${t} COMMAND test_${t})
endforeach()

# =====================================================================
# 基准（PERFORMANCE.md §4：解析器/EventBus 必须带 benchmark 单测）
# =====================================================================
add_executable(bench_eventbus tests/benchmark/bench_eventbus.cpp)
target_link_libraries(bench_eventbus PRIVATE sixer_util)
target_compile_options(bench_eventbus PRIVATE -Wall -Wextra -Werror -O2)
