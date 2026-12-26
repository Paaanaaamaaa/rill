#pragma once
#include <string_view>

namespace rill {

enum class TyKind { NotType, Int, Bool, Str };

struct TyName {
    TyKind kind = TyKind::NotType;
    bool sign = true;
    int width = 0;
    bool bad_width = false;
};

TyName parse_ty_name(std::string_view s);

}
