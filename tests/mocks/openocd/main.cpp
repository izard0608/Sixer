/// @file main.cpp
/// @brief MockOpenOCD 命令行独立启动入口 — `./mock_openocd --port <port>`。

#include "MockOpenOCD.h"

#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <string>

int main(int argc, char* argv[]) {
    uint16_t port = 4444;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::printf("Usage: mock_openocd [--port <port>]\n");
            std::printf("  --port   TCP listen port (default: 4444)\n");
            std::printf("  --help   Show this help\n");
            return 0;
        }
    }

    sixer::testing::MockOpenOCD mock;

    if (!mock.Start(port)) {
        std::fprintf(stderr, "Failed to start MockOpenOCD on port %d\n", port);
        return 1;
    }

    std::printf("MockOpenOCD running on 127.0.0.1:%d. Press Enter to stop...\n", port);
    std::getchar();

    mock.Stop();
    return 0;
}
