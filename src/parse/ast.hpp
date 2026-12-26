#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "lex/token.hpp"

namespace rill {

enum class NodeKind {
    Int, Str, Bool, Name, Bind, Monad, Dyad, Juxt, List, Verb, Train,
    Def, Clause, Block, Match, Arm,
    Orbit, Fixpoint, Quiesce, Alloc, Store, Load, Invoke,
    Sig
};

enum class Sym { None, Func, Val, Mut, Arg, Stream };

enum class Shape { None, List, Call, CallStrand, Unknown };

enum class TK { None, Int, Bool, Str, List, Stream, Other };

struct TySlot {
    TK k = TK::None;
    bool sign = true;
    int width = 0;
    TK ek = TK::None;
    bool esign = true;
    int ewidth = 0;
};

struct Node;
using NodePtr = std::unique_ptr<Node>;

struct Node {
    NodeKind kind;
    Token tok;
    std::string_view adverb;
    bool dots = false;
    bool has_end = false;
    Sym sym = Sym::None;
    int arity = -1;
    Shape shape = Shape::None;
    int decl = -1;
    const Node* sig = nullptr;
    bool annotated = false;
    int tyform = 0;
    int annform = 0;
    TySlot ty;
    Token ann{};
    std::vector<NodePtr> kids;
};

std::string dump(const Node& n, bool resolved = false);

}
