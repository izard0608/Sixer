#include "core/debug/ElfVariableReader.h"
#include "core/debug/VariableMonitor.h"
#include "core/util/ErrorCodes.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

static void test_invalid_elf() {
    const char* path = "test_invalid_variable_image.bin";
    { std::ofstream out(path, std::ios::binary); out << "not an elf"; }
    auto result = sixer::debug::ElfVariableReader::Read(path);
    CHECK(!result);
    CHECK(result.GetError().code == sixer::kErrImageInvalid);
    std::remove(path);
}

static void test_empty_monitor() {
    sixer::debug::DebugSession session;
    sixer::debug::VariableMonitor monitor(session);
    CHECK(monitor.refresh().GetError().code == sixer::kErrInvalidParams);
    CHECK(monitor.watch("missing").GetError().code == sixer::kErrInvalidParams);
}

static void put_le(std::vector<uint8_t>& bytes, size_t offset, uint64_t value, size_t width) {
    for (size_t i = 0; i < width; ++i) bytes[offset + i] = static_cast<uint8_t>(value >> (i * 8));
}

static std::string write_minimal_elf() {
    constexpr size_t section_offset = 0x100;
    constexpr size_t strtab_offset = 0x200;
    constexpr size_t symtab_offset = 0x210;
    constexpr size_t section_count = 3;
    const size_t file_size = section_offset + section_count * 64;
    std::vector<uint8_t> bytes(file_size, 0);
    bytes[0] = 0x7f; bytes[1] = 'E'; bytes[2] = 'L'; bytes[3] = 'F';
    bytes[4] = 2;  // ELF64
    bytes[5] = 1;  // little endian
    put_le(bytes, 40, section_offset, 8);
    put_le(bytes, 58, 64, 2);
    put_le(bytes, 60, section_count, 2);

    const std::string strings("\0g_counter\0", 11);
    bytes.resize(std::max(bytes.size(), strtab_offset + strings.size()));
    std::copy(strings.begin(), strings.end(), bytes.begin() + strtab_offset);
    bytes.resize(std::max(bytes.size(), symtab_offset + 48));
    put_le(bytes, symtab_offset + 24, 1, 4);   // st_name
    bytes[symtab_offset + 24 + 4] = 0x11;      // global object
    put_le(bytes, symtab_offset + 24 + 6, 1, 2); // section index
    put_le(bytes, symtab_offset + 24 + 8, 0x20000000, 8);
    put_le(bytes, symtab_offset + 24 + 16, 4, 8);

    const size_t shstr = section_offset;
    // section 1: .strtab
    put_le(bytes, shstr + 64 + 4, 3, 4);
    put_le(bytes, shstr + 64 + 24, strtab_offset, 8);
    put_le(bytes, shstr + 64 + 32, strings.size(), 8);
    // section 2: .symtab, linked to section 1
    put_le(bytes, shstr + 128 + 4, 2, 4);
    put_le(bytes, shstr + 128 + 24, symtab_offset, 8);
    put_le(bytes, shstr + 128 + 32, 48, 8);
    put_le(bytes, shstr + 128 + 40, 1, 4);
    put_le(bytes, shstr + 128 + 56, 24, 8);

    const std::string path = "test_variable_monitor_minimal.elf";
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path;
}

static void test_elf_variables_and_disconnected_refresh() {
    const std::string path = write_minimal_elf();
    auto parsed = sixer::debug::ElfVariableReader::Read(path);
    CHECK(parsed);
    CHECK(parsed.Value().size() == 1);
    CHECK(parsed.Value()[0].name == "g_counter");
    CHECK(parsed.Value()[0].address == 0x20000000);
    CHECK(parsed.Value()[0].size == 4);

    sixer::debug::DebugSession session;
    sixer::debug::VariableMonitor monitor(session);
    CHECK(monitor.loadElf(path));
    CHECK(monitor.listVariables().size() == 1);
    CHECK(monitor.watch("g_counter"));
    auto refreshed = monitor.refresh();
    CHECK(!refreshed);
    CHECK(refreshed.GetError().code == sixer::kErrTargetNotConnected);
    CHECK(monitor.unwatch("g_counter"));
    std::remove(path.c_str());
}

int main() {
    test_invalid_elf();
    test_empty_monitor();
    test_elf_variables_and_disconnected_refresh();
    if (failures == 0) { std::printf("test_variable_monitor: PASS\n"); return 0; }
    std::fprintf(stderr, "test_variable_monitor: %d failure(s)\n", failures);
    return 1;
}
