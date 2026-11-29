#include "ir/lower.hpp"
#include <string>
#include <functional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace rill {
namespace {

// thrown to get out of the statement we can't lower, caught in run()
struct Abort {};

IrTy int_ty() { return IrTy{64, true, false}; }
IrTy ptr_ty() { return IrTy{64, false, false}; }
IrTy bool_ty() { return IrTy{1, false, true}; }

bool is_wide(const IrTy& t) { return !t.is_bool && t.width > 64; }

bool scalar(const TySlot& s, IrTy& out) {
    if (s.k == TK::Int) {
        out = IrTy{s.width, s.sign, false};
        return true;
    }
    if (s.k == TK::Bool) {
        out = bool_ty();
        return true;
    }
    return false;
}

// item type of a list, only numbers and bools for now
bool elem_of(const TySlot& s, IrTy& out) {
    if (s.k != TK::List) return false;
    if (s.ek == TK::Int) {
        out = IrTy{s.ewidth, s.esign, false};
        return true;
    }
    if (s.ek == TK::Bool) {
        out = bool_ty();
        return true;
    }
    return false;
}

// item type of a stream, same rules as elem_of
bool stream_elem(const TySlot& s, IrTy& out) {
    if (s.k != TK::Stream) return false;
    if (s.ek == TK::Int) {
        out = IrTy{s.ewidth, s.esign, false};
        return true;
    }
    if (s.ek == TK::Bool) {
        out = bool_ty();
        return true;
    }
    return false;
}

// what a parameter or result can be: a scalar, or a list (which is a pointer)
bool value_ty(const TySlot& s, IrTy& out) {
    if (scalar(s, out)) return true;
    if (s.k == TK::Str) {
        out = ptr_ty();
        return true;
    }
    IrTy e;
    if (elem_of(s, e)) {
        out = ptr_ty();
        return true;
    }
    return false;
}

bool is_list(const Node& n) { return n.ty.k == TK::List; }

bool binop(Tok k, Op& op, bool& cmp) {
    cmp = false;
    switch (k) {
        case Tok::Plus:    op = Op::Add; return true;
        case Tok::Minus:   op = Op::Sub; return true;
        case Tok::Star:    op = Op::Mul; return true;
        case Tok::Slash:   op = Op::Div; return true;
        case Tok::Percent: op = Op::Rem; return true;
        case Tok::Amp:     op = Op::And; return true;
        case Tok::Shl:     op = Op::Shl; return true;
        case Tok::Shr:     op = Op::Shr; return true;
        case Tok::Lt:      op = Op::Lt; cmp = true; return true;
        case Tok::Gt:      op = Op::Gt; cmp = true; return true;
        case Tok::Eq:      op = Op::Eq; cmp = true; return true;
        default:           return false;
    }
}

// lit still has its quotes. the lexer already checked the escapes
std::string decode(std::string_view lit) {
    std::string out;
    for (size_t i = 1; i + 1 < lit.size(); ++i) {
        char c = lit[i];
        if (c != '\\') {
            out += c;
            continue;
        }
        char e = lit[++i];
        if (e == 'n') out += '\n';
        else if (e == 't') out += '\t';
        else if (e == '0') out += '\0';
        else out += e;  // the quote and the backslash
    }
    return out;
}

class Lower {
public:
    explicit Lower(Diagnostics& d) : diags_(d) {}

    Module run(std::vector<NodePtr>& program) {
        mod_.fns.emplace_back();
        mod_.fns[0].name = "main";
        find_captured(program);
        // every function exists before any body is lowered, so calls can point forward
        for (auto& n : program) {
            if (n->kind != NodeKind::Def && n->kind != NodeKind::Isomorph) continue;
            fn_index_[n->decl] = static_cast<int>(mod_.fns.size());
            mod_.fns.emplace_back();
            signature(*n, mod_.fns.back());
        }

        cur_ = 0;
        bb_ = new_block();
        for (auto& n : program) {
            NodeKind k = n->kind;
            if (k == NodeKind::Def || k == NodeKind::Isomorph || k == NodeKind::Sig) continue;
            try {
                if (k == NodeKind::Lattice) unsupported(n->tok, "lattice");
                expr(*n);
            } catch (Abort&) {
            }
        }
        int zero = emit_const(int_ty(), 0);
        terminate(Term::Exit, zero);

        for (auto& n : program) {
            if (n->kind != NodeKind::Def && n->kind != NodeKind::Isomorph) continue;
            try {
                def(*n, fn_index_.at(n->decl));
            } catch (Abort&) {
            }
        }
        return std::move(mod_);
    }

private:
    // one step applied to every item of a stream
    struct Stage {
        enum Mode { Negate, Self, Scalar } mode = Scalar;
        Op op = Op::Add;
        int other = -1;           // Scalar: register of the plain value
        bool other_left = false;  // Scalar: the plain value is the left operand
        IrTy in, out;
    };

    // where the items come from, and what happens to each one on the way out
    struct StreamDesc {
        int fn = 0;                 // the function it was made in, its registers only exist there
        IrTy et, out;               // item type at the source, and after the stages
        int start = -1, step = -1;  // [a,b..]: first item and the difference
        Node* orbit = nullptr;      // or an orbit, then seeds is the starting state
        std::vector<int> seeds;
        std::vector<Stage> stages;
    };

    struct Loop {
        int i;     // the counter register
        int head;  // where the loop test is
        int done;  // where to carry on afterwards
    };

    void err(const Token& t, const std::string& msg) {
        diags_.error(t.line, t.col, t.text.empty() ? 1 : static_cast<int>(t.text.size()), msg);
    }

    [[noreturn]] void unsupported(const Token& t, const std::string& what) {
        err(t, "not lowered yet: " + what);
        throw Abort{};
    }

    Function& fn() { return mod_.fns[static_cast<size_t>(cur_)]; }
    Block& blk() { return fn().blocks[static_cast<size_t>(bb_)]; }

    int new_block() {
        fn().blocks.emplace_back();
        return static_cast<int>(fn().blocks.size()) - 1;
    }

    int new_reg(IrTy t) {
        fn().vregs.push_back(t);
        return static_cast<int>(fn().vregs.size()) - 1;
    }

    IrTy reg_ty(int r) { return fn().vregs[static_cast<size_t>(r)]; }

    int emit(Op op, IrTy ty, std::vector<int> args, int dst = -1, u128 imm = 0) {
        Instr in;
        in.op = op;
        in.ty = ty;
        in.args = std::move(args);
        in.dst = dst;
        in.imm = imm;
        blk().code.push_back(std::move(in));
        return dst;
    }

    int emit_const(IrTy t, u128 v) {
        int r = new_reg(t);
        return emit(Op::Const, t, {}, r, v);
    }

    void terminate(Term t, int val = -1, int to = -1, int other = -1) {
        Block& b = blk();
        b.term = t;
        b.val = val;
        b.to = to;
        b.other = other;
    }

    // top-level names that a function reads or writes. main's registers are not
    // visible to functions, so these have to live in memory
    void find_captured(std::vector<NodePtr>& program) {
        std::unordered_set<int> top;
        for (auto& n : program) {
            if (n->kind != NodeKind::Bind) continue;
            const Node& name = *n->kids[0];
            if (name.sym == Sym::Val || name.sym == Sym::Mut) top.insert(name.decl);
        }
        for (auto& n : program)
            if (n->kind == NodeKind::Def || n->kind == NodeKind::Isomorph) scan(*n, top);
    }

    void scan(const Node& n, const std::unordered_set<int>& top) {
        if (n.kind == NodeKind::Name && top.count(n.decl)) captured_.insert(n.decl);
        for (const auto& k : n.kids) scan(*k, top);
    }

    int load_global(int g) {
        IrTy t = mod_.globals[static_cast<size_t>(g)];
        int r = new_reg(t);
        return emit(Op::LoadG, t, {}, r, static_cast<u128>(g));
    }

    // the first <~ makes the cell, a later ~! writes to the same one
    int set_global(Node& n, Node& name, int r, IrTy t) {
        int g;
        auto it = globals_.find(name.decl);
        if (n.tok.kind == Tok::Assign) {
            if (it == globals_.end()) unsupported(name.tok, "a top-level value that failed to lower");
            g = it->second;
        } else {
            g = static_cast<int>(mod_.globals.size());
            mod_.globals.push_back(t);
            globals_[name.decl] = g;
        }
        emit(Op::StoreG, t, {r}, -1, static_cast<u128>(g));
        return r;
    }

    void signature(Node& d, Function& f) {
        f.name = std::string(d.tok.text);
        f.nparams = d.arity;
        const Node& first = *d.kids[0];
        for (int i = 0; i < d.arity; ++i) {
            const Node& p = *first.kids[static_cast<size_t>(i)];
            IrTy t;
            if (!value_ty(p.ty, t)) {
                err(p.tok, "not lowered yet: only numbers, bools and lists of them can be parameters");
                t = int_ty();
            }
            f.vregs.push_back(t);
        }
        f.has_ret = value_ty(d.ty, f.ret);
    }

    void def(Node& d, int index) {
        cur_ = index;
        vars_.clear();
        bb_ = new_block();
        for (auto& c : d.kids) {
            int next = new_block();
            for (int i = 0; i < d.arity; ++i) check_pattern(*c->kids[static_cast<size_t>(i)], i, next);
            int v = expr(*c->kids.back());
            if (fn().has_ret) {
                if (v < 0) unsupported(c->kids.back()->tok, "a body that gives no value");
                terminate(Term::Ret, v);
            } else {
                terminate(Term::Ret);
            }
            bb_ = next;
        }
        terminate(Term::Trap);
    }

    // jumps to `fail` when the pattern doesn't match, otherwise carries on in a new block
    void check_pattern(Node& p, int val, int fail) {
        IrTy t = reg_ty(val);
        if (p.kind == NodeKind::Name) {
            if (p.tok.text == "_") return;
            int d = new_reg(t);
            emit(Op::Copy, t, {val}, d);
            vars_[p.decl] = d;
            return;
        }
        u128 v = 0;
        if (p.kind == NodeKind::Int) parse_u128(p.tok.text, v);
        else if (p.kind == NodeKind::Bool) v = p.tok.text == "#t" ? 1 : 0;
        else if (p.kind == NodeKind::Str) {
            int lit = str_lit(p);
            int c = emit(Op::StrEq, ptr_ty(), {val, lit}, new_reg(bool_ty()));
            int ok = new_block();
            terminate(Term::Br, c, ok, fail);
            bb_ = ok;
            return;
        } else unsupported(p.tok, "string patterns");
        int k = emit_const(t, v);
        int c = emit(Op::Eq, t, {val, k}, new_reg(bool_ty()));
        int ok = new_block();
        terminate(Term::Br, c, ok, fail);
        bb_ = ok;
    }

    // gives back the register holding the value, or -1 when there is no value
    int expr(Node& n) {
        switch (n.kind) {
            case NodeKind::Int: {
                IrTy t;
                if (!scalar(n.ty, t)) unsupported(n.tok, "this number's type");
                u128 v = 0;
                parse_u128(n.tok.text, v);
                return emit_const(t, v);
            }
            case NodeKind::Bool:
                return emit_const(bool_ty(), n.tok.text == "#t" ? 1 : 0);
            case NodeKind::Str:
                return str_lit(n);
            case NodeKind::Name: {
                if (n.ty.k == TK::Stream)
                    unsupported(n.tok, "a stream used as a value, take some first with n#");
                bool value = n.sym == Sym::Val || n.sym == Sym::Mut || n.sym == Sym::Arg;
                if (!value) unsupported(n.tok, "using '" + std::string(n.tok.text) + "' as a value");
                auto g = globals_.find(n.decl);
                if (g != globals_.end()) return load_global(g->second);
                auto it = vars_.find(n.decl);
                if (it == vars_.end()) unsupported(n.tok, "a top-level value that failed to lower");
                return it->second;
            }
            case NodeKind::Bind:  return bind(n);
            case NodeKind::Monad: return monad(n);
            case NodeKind::Dyad:  return dyad(n);
            case NodeKind::Juxt:  return juxt(n);
            case NodeKind::List:  return list(n);
            case NodeKind::Orbit: orbit_def(n); return -1;
            case NodeKind::Match: return match(n);
            case NodeKind::Block: {
                int last = -1;
                for (auto& k : n.kids) last = expr(*k);
                return last;
            }
            case NodeKind::Fixpoint: return fixpoint(n);
            case NodeKind::Quiesce: {
                int c = expr(*n.kids[0]);
                if (c < 0) unsupported(n.tok, "quiesce with no value");
                terminate(Term::Exit, c);
                bb_ = new_block();  // anything after it is dead code, but it needs somewhere to go
                return -1;
            }
            default:
                unsupported(n.tok, "this kind of expression");
        }
    }

    int bind(Node& n) {
        Node& name = *n.kids[0];
        if (name.sym == Sym::Func) unsupported(n.tok, "binding a train");
        if (n.kids[1]->ty.k == TK::Stream) {
            if (n.tok.kind != Tok::Bind) unsupported(n.tok, "a mutable stream");
            StreamDesc d = stream_of(*n.kids[1]);
            freeze(d);
            streams_[name.decl] = d;
            return -1;
        }
        int r = expr(*n.kids[1]);
        if (r < 0) unsupported(n.kids[1]->tok, "binding something that has no value");
        IrTy t = reg_ty(r);
        if (captured_.count(name.decl)) return set_global(n, name, r, t);
        if (n.tok.kind == Tok::Assign) {
            auto it = vars_.find(name.decl);
            if (it == vars_.end()) unsupported(name.tok, "a function changing a top-level value");
            emit(Op::Copy, t, {r}, it->second);
            return it->second;
        }
        // always copy, so a name never shares a register with a mutable one
        int d = new_reg(t);
        emit(Op::Copy, t, {r}, d);
        vars_[name.decl] = d;
        return d;
    }

    int str_lit(Node& n) {
        mod_.strings.push_back(decode(n.tok.text));
        return emit(Op::StrAddr, ptr_ty(), {}, new_reg(ptr_ty()), mod_.strings.size() - 1);
    }

    // a count that is a variable can be negative, a literal can't be
    void check_count(Node& cn, int c) {
        IrTy t = reg_ty(c);
        if (cn.kind == NodeKind::Int || !t.sign || t.is_bool) return;
        int z = emit_const(t, 0);
        int neg = emit(Op::Lt, t, {c, z}, new_reg(bool_ty()));
        int bad = new_block(), ok = new_block();
        terminate(Term::Br, neg, bad, ok);
        bb_ = bad;
        terminate(Term::Trap, -1, 2);  // to == 2 is the negative count message
        bb_ = ok;
    }

    // [a..b], both ends included. an empty list when b is below a
    int range(Node& n) {
        if (n.kids.size() != 2) unsupported(n.tok, "finite ranges with a step like [1,3..9]");
        IrTy et;
        if (!elem_of(n.ty, et) || et.is_bool) unsupported(n.tok, "ranges of this element type");
        if (is_wide(et)) unsupported(n.tok, "ranges of integers wider than 64 bits");
        IrTy ut = ptr_ty();
        int hi = expr(*n.kids[1]);
        int lo = expr(*n.kids[0]);
        if (lo < 0 || hi < 0) unsupported(n.tok, "a range end with no value");
        // the count is worked out as u64, hi - lo is right for every 64 bit type that way
        int cnt = new_reg(ut);
        int zero = emit_const(ut, 0);
        emit(Op::Copy, ut, {zero}, cnt);
        int back = emit(Op::Lt, et, {hi, lo}, new_reg(bool_ty()));
        int calc = new_block(), go = new_block();
        terminate(Term::Br, back, go, calc);
        bb_ = calc;
        int diff = emit(Op::Sub, ut, {hi, lo}, new_reg(ut));
        int one = emit_const(ut, 1);
        int c1 = emit(Op::Add, ut, {diff, one}, new_reg(ut));
        emit(Op::Copy, ut, {c1}, cnt);
        terminate(Term::Jmp, -1, go);
        bb_ = go;
        int res = emit(Op::Alloc, et, {cnt}, new_reg(ptr_ty()));
        int cur = new_reg(et);
        emit(Op::Copy, et, {lo}, cur);
        int step = emit_const(et, 1);
        Loop l = loop_open(cnt);
        emit(Op::LStore, et, {res, l.i, cur});
        int nx = emit(Op::Add, et, {cur, step}, new_reg(et));
        emit(Op::Copy, et, {nx}, cur);
        loop_close(l);
        return res;
    }

    // ---- loops ----

    // runs the body for i in 0..count, the body block is current when this returns
    Loop loop_open(int count) {
        IrTy it = int_ty();
        int i = new_reg(it);
        int z = emit_const(it, 0);
        emit(Op::Copy, it, {z}, i);
        int head = new_block(), body = new_block(), done = new_block();
        terminate(Term::Jmp, -1, head);
        bb_ = head;
        int c = emit(Op::Lt, it, {i, count}, new_reg(bool_ty()));
        terminate(Term::Br, c, body, done);
        bb_ = body;
        return {i, head, done};
    }

    void loop_close(const Loop& l) {
        IrTy it = int_ty();
        int one = emit_const(it, 1);
        int next = emit(Op::Add, it, {l.i, one}, new_reg(it));
        emit(Op::Copy, it, {next}, l.i);
        terminate(Term::Jmp, -1, l.head);
        bb_ = l.done;
    }

    // ---- streams ----

    // a stream is never stored. a pipeline like  +/ 10 # *~ [1,3..]  becomes one loop that makes
    // each item, pushes it through the stages and hands it to whatever consumes it. a stream
    // bound to a name keeps its description and runs again from the start at every use

    int snapshot(int r) {
        IrTy t = reg_ty(r);
        int c = new_reg(t);
        return emit(Op::Copy, t, {r}, c);
    }

    // copy the registers a description reads, so a later ~! can't change a stream under it
    void freeze(StreamDesc& d) {
        if (d.start >= 0) d.start = snapshot(d.start);
        if (d.step >= 0) d.step = snapshot(d.step);
        for (int& s : d.seeds) s = snapshot(s);
        for (Stage& st : d.stages)
            if (st.other >= 0) st.other = snapshot(st.other);
    }

    std::vector<Node*> orbit_names(Node& state) {
        std::vector<Node*> v;
        if (state.kind == NodeKind::Name) v.push_back(&state);
        else for (auto& k : state.kids) v.push_back(k.get());
        return v;
    }

    // with several state values the seed and the step are written as strands
    std::vector<Node*> orbit_parts(Node& x, size_t names) {
        std::vector<Node*> v;
        if (names > 1 && x.kind == NodeKind::Juxt) for (auto& k : x.kids) v.push_back(k.get());
        else v.push_back(&x);
        return v;
    }

    void orbit_def(Node& n) {
        std::vector<Node*> names = orbit_names(*n.kids[1]);
        std::vector<Node*> seeds = orbit_parts(*n.kids[0], names.size());
        std::vector<Node*> steps = orbit_parts(*n.kids[2], names.size());
        if (seeds.size() != names.size() || steps.size() != names.size())
            unsupported(n.tok, "an orbit whose seed and step don't match its state");
        StreamDesc d;
        d.fn = cur_;
        d.orbit = &n;
        d.seeds.resize(names.size());
        for (size_t i = names.size(); i-- > 0;) {
            int r = expr(*seeds[i]);
            if (r < 0 || is_list(*seeds[i]))
                unsupported(seeds[i]->tok, "an orbit state that is not a single value");
            d.seeds[i] = r;
        }
        d.et = reg_ty(d.seeds[0]);
        d.out = d.et;
        freeze(d);
        if (n.decl >= 0) streams_[n.decl] = d;
    }

    StreamDesc stream_of(Node& n) {
        switch (n.kind) {
            case NodeKind::List:  return stream_source(n);
            case NodeKind::Monad: return stream_monad(n);
            case NodeKind::Dyad:  return stream_dyad(n);
            case NodeKind::Name: {
                auto it = streams_.find(n.decl);
                if (it == streams_.end()) unsupported(n.tok, "this stream");
                if (it->second.fn != cur_) unsupported(n.tok, "a stream defined outside this function");
                return it->second;
            }
            default:
                unsupported(n.tok, "this kind of stream");
        }
    }

    // [a..] and [a,b..]
    StreamDesc stream_source(Node& n) {
        if (!n.dots || n.has_end) unsupported(n.tok, "this kind of stream");
        if (n.kids.size() > 2) unsupported(n.tok, "a stream with more than two start values");
        IrTy et;
        if (!stream_elem(n.ty, et) || et.is_bool) unsupported(n.tok, "streams of this element type");
        StreamDesc d;
        d.fn = cur_;
        d.et = et;
        d.out = et;
        int second = -1;
        if (n.kids.size() == 2) second = expr(*n.kids[1]);
        int first = expr(*n.kids[0]);
        if (first < 0 || (n.kids.size() == 2 && second < 0))
            unsupported(n.tok, "a stream start with no value");
        d.start = first;
        d.step = second < 0 ? emit_const(et, 1) : emit(Op::Sub, et, {second, first}, new_reg(et));
        return d;
    }

    // *~ s and -s
    StreamDesc stream_monad(Node& n) {
        Tok k = n.tok.kind;
        Stage st;
        if (n.adverb == "~") {
            Op op = Op::Add;
            bool cmp = false;
            if (!binop(k, op, cmp) || cmp)
                unsupported(n.tok, "the adverb '~' on '" + std::string(n.tok.text) + "'");
            st.mode = Stage::Self;
            st.op = op;
        } else if (n.adverb.empty() && k == Tok::Minus) {
            st.mode = Stage::Negate;
        } else {
            unsupported(n.tok, "this verb on a stream");
        }
        StreamDesc d = stream_of(*n.kids[0]);
        if (d.out.is_bool) unsupported(n.tok, "arithmetic on a stream of bools");
        st.in = d.out;
        st.out = d.out;
        d.stages.push_back(st);
        return d;
    }

    // a stream with one plain value, on either side
    StreamDesc stream_dyad(Node& n) {
        Op op = Op::Add;
        bool cmp = false;
        if (!n.adverb.empty() || !binop(n.tok.kind, op, cmp))
            unsupported(n.tok, "this verb on a stream");
        Node& ln = *n.kids[0];
        Node& rn = *n.kids[1];
        bool sl = ln.ty.k == TK::Stream, sr = rn.ty.k == TK::Stream;
        if (sl && sr) unsupported(n.tok, "zipping two streams");
        Node& sn = sl ? ln : rn;
        Node& on = sl ? rn : ln;
        if (is_list(on)) unsupported(n.tok, "a stream together with a list");
        // right side first, same as everywhere else
        StreamDesc d;
        int other;
        if (sl) {
            other = expr(on);
            d = stream_of(sn);
        } else {
            d = stream_of(sn);
            other = expr(on);
        }
        if (other < 0) unsupported(on.tok, "an operand with no value");
        if (d.out.is_bool) unsupported(n.tok, "arithmetic on a stream of bools");
        Stage st;
        st.mode = Stage::Scalar;
        st.op = op;
        st.other = other;
        st.other_left = !sl;
        st.in = d.out;
        st.out = cmp ? bool_ty() : d.out;
        d.stages.push_back(st);
        d.out = st.out;
        return d;
    }

    int apply_stage(const Stage& s, int x) {
        switch (s.mode) {
            case Stage::Negate:
                return emit(Op::Neg, s.in, {x}, new_reg(s.in));
            case Stage::Self:
                return emit(s.op, s.in, {x, x}, new_reg(s.out));
            case Stage::Scalar: {
                int a = s.other_left ? s.other : x;
                int b = s.other_left ? x : s.other;
                return emit(s.op, s.in, {a, b}, new_reg(s.out));
            }
        }
        return x;
    }

    // runs body(item, index) for the first `count` items. the body block is where the
    // consumer's code goes, the loop is closed here
    void gen_loop(const StreamDesc& d, int count, const std::function<void(int, int)>& body) {
        std::vector<int> st;
        std::vector<Node*> names, steps;
        if (d.orbit) {
            names = orbit_names(*d.orbit->kids[1]);
            steps = orbit_parts(*d.orbit->kids[2], names.size());
            for (int s : d.seeds) {
                int r = new_reg(reg_ty(s));
                emit(Op::Copy, reg_ty(s), {s}, r);
                st.push_back(r);
            }
        } else {
            int r = new_reg(d.et);
            emit(Op::Copy, d.et, {d.start}, r);
            st.push_back(r);
        }
        Loop l = loop_open(count);
        int x = st[0];
        for (const Stage& s : d.stages) x = apply_stage(s, x);
        body(x, l.i);

        if (d.orbit) {
            for (size_t j = 0; j < names.size(); ++j)
                if (names[j]->tok.text != "_") vars_[names[j]->decl] = st[j];
            // every new value is worked out before any state register changes. they go
            // through a copy because a step like  b a  hands back the state registers themselves
            std::vector<int> nxt(names.size());
            for (size_t j = names.size(); j-- > 0;) {
                int v = expr(*steps[j]);
                if (v < 0) unsupported(steps[j]->tok, "an orbit step with no value");
                int tmp = new_reg(reg_ty(v));
                emit(Op::Copy, reg_ty(v), {v}, tmp);
                nxt[j] = tmp;
            }
            for (size_t j = 0; j < names.size(); ++j) emit(Op::Copy, reg_ty(st[j]), {nxt[j]}, st[j]);
        } else {
            int nx = emit(Op::Add, d.et, {st[0], d.step}, new_reg(d.et));
            emit(Op::Copy, d.et, {nx}, st[0]);
        }
        loop_close(l);
    }

    // n # stream, as a list
    int take_stream(Node& n) {
        Node& cn = *n.kids[0];
        StreamDesc d = stream_of(*n.kids[1]);
        int c = expr(cn);
        if (c < 0) unsupported(cn.tok, "a count with no value");
        if (is_wide(reg_ty(c))) unsupported(cn.tok, "a count wider than 64 bits");
        check_count(cn, c);
        int res = emit(Op::Alloc, d.out, {c}, new_reg(ptr_ty()));
        gen_loop(d, c, [&](int x, int i) { emit(Op::LStore, d.out, {res, i, x}); });
        return res;
    }

    // +/ and */ of n # stream, no list in between. only for the folds where the order of
    // the items doesn't matter
    int fold_stream(Node& take_node, Op op, int ident) {
        Node& cn = *take_node.kids[0];
        StreamDesc d = stream_of(*take_node.kids[1]);
        int c = expr(cn);
        if (c < 0) unsupported(cn.tok, "a count with no value");
        if (is_wide(reg_ty(c))) unsupported(cn.tok, "a count wider than 64 bits");
        check_count(cn, c);
        if (d.out.is_bool) unsupported(take_node.tok, "folding a stream of bools");
        IrTy et = d.out;
        int acc = new_reg(et);
        int id = emit_const(et, ident);
        emit(Op::Copy, et, {id}, acc);
        gen_loop(d, c, [&](int x, int) {
            int r = emit(op, et, {x, acc}, new_reg(et));
            emit(Op::Copy, et, {r}, acc);
        });
        return acc;
    }

    // ---- lists ----

    // items are stored right to left, same direction everything else is evaluated
    int build_list(Node& at, std::vector<Node*>& items) {
        IrTy et;
        if (!scalar(items[0]->ty, et)) unsupported(at.tok, "lists of this element type");
        IrTy it = int_ty();
        int count = emit_const(it, items.size());
        int res = emit(Op::Alloc, et, {count}, new_reg(ptr_ty()));
        for (size_t k = items.size(); k-- > 0;) {
            int v = expr(*items[k]);
            if (v < 0) unsupported(items[k]->tok, "a list item with no value");
            int idx = emit_const(it, k);
            emit(Op::LStore, et, {res, idx, v});
        }
        return res;
    }

    int list(Node& n) {
        if (n.dots && n.has_end) return range(n);
        if (n.dots)
            unsupported(n.tok, n.has_end ? "finite ranges like [1..10]"
                                         : "a stream used as a value, take some first with n#");
        std::vector<Node*> items;
        for (auto& k : n.kids) items.push_back(k.get());
        return build_list(n, items);
    }

    void print_list(Node& listn, int p) {
        IrTy et;
        if (!elem_of(listn.ty, et)) unsupported(listn.tok, "lists of this element type");
        IrTy it = int_ty();
        int len = emit(Op::LLen, ptr_ty(), {p}, new_reg(it));
        Loop l = loop_open(len);
        // a space before every item except the first
        int z = emit_const(it, 0);
        int c = emit(Op::Gt, it, {l.i, z}, new_reg(bool_ty()));
        int sp = new_block(), go = new_block();
        terminate(Term::Br, c, sp, go);
        bb_ = sp;
        emit(Op::PrintCh, IrTy{}, {}, -1, 32);
        terminate(Term::Jmp, -1, go);
        bb_ = go;
        int x = emit(Op::LLoad, et, {p, l.i}, new_reg(et));
        emit(Op::PrintN, et, {x});
        loop_close(l);
        emit(Op::PrintCh, IrTy{}, {}, -1, 10);
    }

    // a list or a scalar on either side. two lists are zipped
    int elementwise(Node& at, Op op, bool cmp, int a, int b, bool la, bool lb, const Node& shape) {
        IrTy et;
        if (!elem_of(shape.ty, et)) unsupported(at.tok, "lists of this element type");
        int lena = -1, lenb = -1;
        if (la) lena = emit(Op::LLen, ptr_ty(), {a}, new_reg(int_ty()));
        if (lb) lenb = emit(Op::LLen, ptr_ty(), {b}, new_reg(int_ty()));
        if (la && lb && a != b) {
            int same = emit(Op::Eq, int_ty(), {lena, lenb}, new_reg(bool_ty()));
            int ok = new_block(), bad = new_block();
            terminate(Term::Br, same, ok, bad);
            bb_ = bad;
            terminate(Term::Trap, -1, 1);  // to == 1 is the length message
            bb_ = ok;
        }
        int len = la ? lena : lenb;
        IrTy rt = cmp ? bool_ty() : et;
        int res = emit(Op::Alloc, rt, {len}, new_reg(ptr_ty()));
        Loop l = loop_open(len);
        int x = la ? emit(Op::LLoad, et, {a, l.i}, new_reg(et)) : a;
        int y = lb ? emit(Op::LLoad, et, {b, l.i}, new_reg(et)) : b;
        int z = emit(op, et, {x, y}, new_reg(rt));
        emit(Op::LStore, rt, {res, l.i, z});
        loop_close(l);
        return res;
    }

    int map_neg(int a, IrTy et) {
        int len = emit(Op::LLen, ptr_ty(), {a}, new_reg(int_ty()));
        int res = emit(Op::Alloc, et, {len}, new_reg(ptr_ty()));
        Loop l = loop_open(len);
        int x = emit(Op::LLoad, et, {a, l.i}, new_reg(et));
        int y = emit(Op::Neg, et, {x}, new_reg(et));
        emit(Op::LStore, et, {res, l.i, y});
        loop_close(l);
        return res;
    }

    // +/ -/ */ go from the right, and start from 0 or 1 so an empty list works too
    int fold(Node& n) {
        Tok k = n.tok.kind;
        if (k != Tok::Plus && k != Tok::Minus && k != Tok::Star)
            unsupported(n.tok, "folding with '" + std::string(n.tok.text) + "'");
        Op op = Op::Add;
        bool cmp = false;
        binop(k, op, cmp);
        Node& arg = *n.kids[0];
        if ((k == Tok::Plus || k == Tok::Star) && arg.kind == NodeKind::Dyad &&
            arg.tok.kind == Tok::Hash && arg.adverb.empty() && arg.kids[1]->ty.k == TK::Stream)
            return fold_stream(arg, op, k == Tok::Star ? 1 : 0);
        int p = expr(arg);
        if (p < 0) unsupported(arg.tok, "folding something with no value");
        if (!is_list(arg)) return p;  // one value folds to itself
        IrTy et;
        if (!elem_of(arg.ty, et)) unsupported(arg.tok, "lists of this element type");
        if (et.is_bool) unsupported(n.tok, "folding a list of bools");
        IrTy it = int_ty();
        int len = emit(Op::LLen, ptr_ty(), {p}, new_reg(it));
        int acc = new_reg(et);
        int id = emit_const(et, k == Tok::Star ? 1 : 0);
        emit(Op::Copy, et, {id}, acc);
        int i = new_reg(it);
        emit(Op::Copy, it, {len}, i);
        int head = new_block(), body = new_block(), done = new_block();
        terminate(Term::Jmp, -1, head);
        bb_ = head;
        int z = emit_const(it, 0);
        int c = emit(Op::Gt, it, {i, z}, new_reg(bool_ty()));
        terminate(Term::Br, c, body, done);
        bb_ = body;
        int one = emit_const(it, 1);
        int j = emit(Op::Sub, it, {i, one}, new_reg(it));
        emit(Op::Copy, it, {j}, i);
        int x = emit(Op::LLoad, et, {p, i}, new_reg(et));
        int r = emit(op, et, {x, acc}, new_reg(et));
        emit(Op::Copy, et, {r}, acc);
        terminate(Term::Jmp, -1, head);
        bb_ = done;
        return acc;
    }

    // *~ x is x * x, on a list it is done item by item
    int selfop(Node& n) {
        Op op = Op::Add;
        bool cmp = false;
        if (!binop(n.tok.kind, op, cmp) || cmp)
            unsupported(n.tok, "the adverb '~' on '" + std::string(n.tok.text) + "'");
        Node& arg = *n.kids[0];
        int a = expr(arg);
        if (a < 0) unsupported(arg.tok, "an operand with no value");
        if (!is_list(arg)) {
            IrTy t = reg_ty(a);
            return emit(op, t, {a, a}, new_reg(t));
        }
        return elementwise(n, op, false, a, a, true, true, arg);
    }

    // n # x
    int take(Node& n) {
        if (n.kids[1]->ty.k == TK::Stream) return take_stream(n);
        return take_list(n);
    }

    int take_list(Node& n) {
        Node& cn = *n.kids[0];
        Node& xn = *n.kids[1];
        int x = expr(xn);
        int c = expr(cn);
        if (x < 0 || c < 0) unsupported(n.tok, "an operand with no value");
        if (is_wide(reg_ty(c))) unsupported(cn.tok, "a count wider than 64 bits");
        check_count(cn, c);
        bool from_list = is_list(xn);
        IrTy et;
        if (from_list) {
            if (!elem_of(xn.ty, et)) unsupported(xn.tok, "lists of this element type");
        } else if (!scalar(xn.ty, et)) {
            unsupported(xn.tok, "repeating this kind of value");
        }
        int res = emit(Op::Alloc, et, {c}, new_reg(ptr_ty()));
        Loop l = loop_open(c);
        int v = from_list ? emit(Op::LLoad, et, {x, l.i}, new_reg(et)) : x;
        emit(Op::LStore, et, {res, l.i, v});
        loop_close(l);
        return res;
    }

    // x @ i
    int at_index(Node& n) {
        Node& xn = *n.kids[0];
        Node& idxn = *n.kids[1];
        int i = expr(idxn);
        int x = expr(xn);
        if (i < 0 || x < 0) unsupported(n.tok, "an operand with no value");
        IrTy et;
        if (xn.ty.k == TK::Str) {
            if (is_wide(reg_ty(i))) unsupported(idxn.tok, "an index wider than 64 bits");
            IrTy byte{8, false, false};
            return emit(Op::SLoad, byte, {x, i}, new_reg(byte));
        }
        if (!is_list(xn) || !elem_of(xn.ty, et)) unsupported(n.tok, "indexing this");
        if (is_wide(reg_ty(i))) unsupported(idxn.tok, "an index wider than 64 bits");
        return emit(Op::LLoad, et, {x, i}, new_reg(et));
    }

    int monad(Node& n) {
        Tok k = n.tok.kind;
        Node& arg = *n.kids[0];
        if (n.adverb == "/") return fold(n);
        if (n.adverb == "~") return selfop(n);
        if (!n.adverb.empty()) unsupported(n.tok, "the adverb '" + std::string(n.adverb) + "'");
        if (k == Tok::Print) {
            if (arg.kind == NodeKind::Str) {
                mod_.strings.push_back(decode(arg.tok.text));
                emit(Op::PrintStr, IrTy{}, {}, -1, mod_.strings.size() - 1);
                return -1;
            }
            int a = expr(arg);
            if (a < 0) unsupported(arg.tok, "printing something with no value");
            if (arg.ty.k == TK::Str) {
                emit(Op::PrintS, ptr_ty(), {a});
                return -1;
            }
            if (is_list(arg)) {
                print_list(arg, a);
                return -1;
            }
            emit(Op::Print, reg_ty(a), {a});
            return -1;
        }
        if (k == Tok::Minus) {
            int a = expr(arg);
            if (a < 0) unsupported(arg.tok, "negating something with no value");
            if (is_list(arg)) {
                IrTy et;
                if (!elem_of(arg.ty, et)) unsupported(arg.tok, "lists of this element type");
                return map_neg(a, et);
            }
            IrTy t = reg_ty(a);
            return emit(Op::Neg, t, {a}, new_reg(t));
        }
        if (k == Tok::Hash) {
            int a = expr(arg);
            if (a < 0) unsupported(arg.tok, "the length of something with no value");
            if (!is_list(arg) && arg.ty.k != TK::Str) return emit_const(int_ty(), 1);
            return emit(Op::LLen, ptr_ty(), {a}, new_reg(int_ty()));
        }
        unsupported(n.tok, "the verb '" + std::string(n.tok.text) + "' with one argument");
    }

    int dyad(Node& n) {
        if (!n.adverb.empty()) unsupported(n.tok, "the adverb '" + std::string(n.adverb) + "'");
        Tok k = n.tok.kind;
        if (k == Tok::Hash) return take(n);
        if (k == Tok::At) return at_index(n);
        Op op = Op::Add;
        bool cmp = false;
        if (!binop(k, op, cmp))
            unsupported(n.tok, "the verb '" + std::string(n.tok.text) + "' with two arguments");
        Node& ln = *n.kids[0];
        Node& rn = *n.kids[1];
        // right side first, same direction the language reads
        int b = expr(rn);
        int a = expr(ln);
        if (a < 0 || b < 0) unsupported(n.tok, "an operand with no value");
        if (ln.ty.k == TK::Str || rn.ty.k == TK::Str) {
            if (op != Op::Eq) unsupported(n.tok, "this verb on strings");
            return emit(Op::StrEq, ptr_ty(), {a, b}, new_reg(bool_ty()));
        }
        bool la = is_list(ln), lb = is_list(rn);
        if (!la && !lb) {
            IrTy t = reg_ty(a);
            return emit(op, t, {a, b}, new_reg(cmp ? bool_ty() : t));
        }
        return elementwise(n, op, cmp, a, b, la, lb, la ? ln : rn);
    }

    int juxt(Node& n) {
        if (n.shape == Shape::List) {
            std::vector<Node*> items;
            for (auto& k : n.kids) items.push_back(k.get());
            return build_list(n, items);
        }
        if (n.shape == Shape::Unknown) unsupported(n.tok, "applying a function argument");
        if (n.shape != Shape::Call && n.shape != Shape::CallStrand) unsupported(n.tok, "this juxtaposition");
        Node& head = *n.kids[0];
        if (head.kind != NodeKind::Name || head.sym != Sym::Func) unsupported(n.tok, "calling this");
        auto it = fn_index_.find(head.decl);
        if (it == fn_index_.end()) unsupported(head.tok, "calling a bound train or a nested function");
        int callee = it->second;

        std::vector<int> args;
        if (n.shape == Shape::CallStrand) {
            // sq 1 2 is sq applied to the list 1 2
            std::vector<Node*> items;
            for (size_t i = 1; i < n.kids.size(); ++i) items.push_back(n.kids[i].get());
            args.push_back(build_list(n, items));
        } else {
            args.resize(n.kids.size() - 1);
            for (size_t i = n.kids.size(); i-- > 1;) {
                int a = expr(*n.kids[i]);
                if (a < 0) unsupported(n.kids[i]->tok, "an argument with no value");
                args[i - 1] = a;
            }
        }
        const Function& f = mod_.fns[static_cast<size_t>(callee)];
        IrTy rt = f.ret;
        int dst = f.has_ret ? new_reg(rt) : -1;
        return emit(Op::Call, rt, std::move(args), dst, callee);
    }

    int fixpoint(Node& n) {
        Node& e = *n.kids[0];
        if (e.kind != NodeKind::Juxt || e.shape != Shape::Call || e.kids.size() != 2 ||
            e.kids[0]->kind != NodeKind::Name || e.kids[0]->sym != Sym::Func)
            unsupported(n.tok, "fixpoint needs a function and a seed");
        Node& head = *e.kids[0];
        auto it = fn_index_.find(head.decl);
        if (it == fn_index_.end()) unsupported(head.tok, "fixpoint of a bound train");
        int callee = it->second;
        IrTy t;
        if (!scalar(e.ty, t)) unsupported(n.tok, "fixpoint of lists, strings and the like");
        int seed = expr(*e.kids[1]);
        if (seed < 0) unsupported(e.kids[1]->tok, "a seed with no value");
        int cur = new_reg(t);
        emit(Op::Copy, t, {seed}, cur);
        int head_b = new_block(), body = new_block(), done = new_block();
        terminate(Term::Jmp, -1, head_b);
        bb_ = head_b;
        int nx = emit(Op::Call, t, {cur}, new_reg(t), callee);
        int same = emit(Op::Eq, t, {nx, cur}, new_reg(bool_ty()));
        terminate(Term::Br, same, done, body);
        bb_ = body;
        emit(Op::Copy, t, {nx}, cur);
        terminate(Term::Jmp, -1, head_b);
        bb_ = done;
        return cur;
    }

    int match(Node& n) {
        int s = expr(*n.kids[0]);
        if (s < 0) unsupported(n.kids[0]->tok, "matching on something with no value");
        int join = new_block();
        int res = -1;
        for (size_t i = 1; i < n.kids.size(); ++i) {
            Node& arm = *n.kids[i];
            if (arm.kids.size() != 2) unsupported(arm.tok, "matching several values at once");
            int next = new_block();
            check_pattern(*arm.kids[0], s, next);
            int v = expr(*arm.kids[1]);
            if (v >= 0) {
                if (res < 0) res = new_reg(reg_ty(v));
                emit(Op::Copy, reg_ty(res), {v}, res);
            }
            terminate(Term::Jmp, -1, join);
            bb_ = next;
        }
        terminate(Term::Trap);  // no arm matched
        bb_ = join;
        return res;
    }

    Diagnostics& diags_;
    Module mod_;
    std::unordered_map<int, int> fn_index_;  // declaration id of a def -> index in mod_.fns
    std::unordered_set<int> captured_;       // top-level names that a function uses
    std::unordered_map<int, int> globals_;   // declaration id -> index in mod_.globals
    std::unordered_map<int, StreamDesc> streams_;  // streams bound to a name, run again at every use
    std::unordered_map<int, int> vars_;      // declaration id -> register, per function
    int cur_ = 0;
    int bb_ = 0;
};

}  // namespace

Module lower(std::vector<NodePtr>& program, Diagnostics& diags) {
    return Lower(diags).run(program);
}

}  // namespace rill
