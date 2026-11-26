#include "ElfVariableReader.h"

#include <fstream>
#include <iterator>
#include <limits>

#include "core/util/ErrorCodes.h"

namespace sixer::debug {
namespace {

uint64_t readLe(const std::vector<uint8_t>& b, size_t off, size_t count) {
    uint64_t value = 0;
    for (size_t i = 0; i < count; ++i) value |= uint64_t{b[off + i]} << (8 * i);
    return value;
}

bool fits(const std::vector<uint8_t>& b, uint64_t off, uint64_t size) {
    return off <= b.size() && size <= b.size() - off;
}

Result<std::vector<VariableInfo>> invalid() {
    return Result<std::vector<VariableInfo>>::Fail(kErrImageInvalid, "Invalid or unsupported ELF file");
}

} // namespace

Result<std::vector<VariableInfo>> ElfVariableReader::Read(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return Result<std::vector<VariableInfo>>::Fail(kErrImageInvalid, "Cannot open ELF file");
    const std::vector<uint8_t> b{std::istreambuf_iterator<char>(input), {}};
    if (b.size() < 16 || b[0] != 0x7f || b[1] != 'E' || b[2] != 'L' || b[3] != 'F' ||
        b[5] != 1 || (b[4] != 1 && b[4] != 2)) return invalid();

    const bool is64 = b[4] == 2;
    const size_t ehsize = is64 ? 64 : 52;
    if (b.size() < ehsize) return invalid();
    const uint64_t shoff = readLe(b, is64 ? 40 : 32, is64 ? 8 : 4);
    const uint16_t shentsize = static_cast<uint16_t>(readLe(b, is64 ? 58 : 46, 2));
    const uint16_t shnum = static_cast<uint16_t>(readLe(b, is64 ? 60 : 48, 2));
    if (shentsize < (is64 ? 64 : 40) || shnum == 0 ||
        !fits(b, shoff, uint64_t{shentsize} * shnum)) return invalid();

    struct Section { uint32_t type; uint64_t off, size, link, entsize; };
    std::vector<Section> sections;
    sections.reserve(shnum);
    for (uint16_t i = 0; i < shnum; ++i) {
        const size_t o = static_cast<size_t>(shoff + uint64_t{i} * shentsize);
        sections.push_back({static_cast<uint32_t>(readLe(b, o + 4, 4)),
            readLe(b, o + (is64 ? 24 : 16), is64 ? 8 : 4),
            readLe(b, o + (is64 ? 32 : 20), is64 ? 8 : 4),
            readLe(b, o + (is64 ? 40 : 24), 4),
            readLe(b, o + (is64 ? 56 : 36), is64 ? 8 : 4)});
    }

    std::vector<VariableInfo> vars;
    for (const auto& sec : sections) {
        if ((sec.type != 2 && sec.type != 11) || sec.link >= sections.size() ||
            sec.entsize < (is64 ? 24 : 16) || sec.entsize == 0 || !fits(b, sec.off, sec.size)) continue;
        const auto& strings = sections[sec.link];
        if (!fits(b, strings.off, strings.size)) continue;
        for (uint64_t pos = 0; sec.entsize <= sec.size - pos; pos += sec.entsize) {
            const size_t o = static_cast<size_t>(sec.off + pos);
            const uint32_t nameOff = static_cast<uint32_t>(readLe(b, o, 4));
            const uint8_t info = b[o + (is64 ? 4 : 12)];
            const uint8_t symType = info & 0x0f;
            const uint16_t shndx = static_cast<uint16_t>(readLe(b, o + (is64 ? 6 : 14), 2));
            const uint64_t address = readLe(b, o + (is64 ? 8 : 4), is64 ? 8 : 4);
            const uint64_t size = readLe(b, o + (is64 ? 16 : 8), is64 ? 8 : 4);
            if (symType != 1 || shndx == 0 || size == 0 || nameOff >= strings.size) continue;
            const size_t start = static_cast<size_t>(strings.off + nameOff);
            size_t end = start;
            const size_t limit = static_cast<size_t>(strings.off + strings.size);
            while (end < limit && b[end] != 0) ++end;
            if (end == start || end == limit) continue;
            vars.push_back({std::string(reinterpret_cast<const char*>(b.data() + start), end - start), address, size});
        }
    }
    return Result<std::vector<VariableInfo>>::Ok(std::move(vars));
}

} // namespace sixer::debug
