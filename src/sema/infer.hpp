#pragma once
#include <string>
#include <vector>
#include "common/diag.hpp"
#include "parse/ast.hpp"

namespace rill {

std::vector<std::string> infer(std::vector<NodePtr>& program, Diagnostics& diags);

}  // namespace rill
