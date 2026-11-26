#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/util/Error.h"

namespace sixer::debug {

struct VariableInfo {
    std::string name;
    uint64_t address = 0;
    uint64_t size = 0;
};

class ElfVariableReader {
public:
    static Result<std::vector<VariableInfo>> Read(const std::string& path);
};

} // namespace sixer::debug
