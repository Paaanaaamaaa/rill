#pragma once
#include <string>
#include "ir/ir.hpp"

namespace rill {

bool codegen_x86(const Module& m, std::string& asm_text, std::string& error);

}  // namespace rill
