#include "backend/codegen.hpp"
#include <string>
#include <vector>

namespace rill {
namespace {

const char* RUNTIME = R"(
rt_print_u:
    sub rsp, 32
    lea rsi, [rsp + 31]
    mov byte ptr [rsi], 10
    mov rax, rdi
    mov ecx, 10
.Lrt_u_loop:
    xor edx, edx
    div rcx
    add dl, 48
    dec rsi
    mov byte ptr [rsi], dl
    test rax, rax
    jnz .Lrt_u_loop
    lea rdx, [rsp + 32]
    sub rdx, rsi
    sub rdx, r15
    mov edi, 1
    mov eax, 1
    syscall
    add rsp, 32
    ret

rt_print_i:
    test rdi, rdi
    jns rt_print_u
    push rdi
    lea rsi, [rip + rt_minus]
    mov edx, 1
    mov edi, 1
    mov eax, 1
    syscall
    pop rdi
    neg rdi
    jmp rt_print_u

rt_print_b:
    lea rsi, [rip + rt_bool_txt]
    test rdi, rdi
    jz .Lrt_b_go
    add rsi, 3
.Lrt_b_go:
    mov edx, 3
    sub rdx, r15
    mov edi, 1
    mov eax, 1
    syscall
    ret

rt_trap:
    mov edi, 2
    lea rsi, [rip + rt_trap_msg]
    mov edx, 25
    mov eax, 1
    syscall
    mov edi, 1
    mov eax, 60
    syscall

rt_divzero:
    mov edi, 2
    lea rsi, [rip + rt_div_msg]
    mov edx, 23
    mov eax, 1
    syscall
    mov edi, 1
    mov eax, 60
    syscall

# 128 bit unsigned divide, one bit per round
# in: rdx:rax dividend, r9:r8 divisor (not zero)
# out: rdx:rax quotient, r11:r10 remainder. clobbers rcx rsi rdi
rt_udivmod128:
    xor r10d, r10d
    xor r11d, r11d
    mov ecx, 128
.Lrt_dm_loop:
    shl rax, 1
    rcl rdx, 1
    rcl r10, 1
    rcl r11, 1
    jc .Lrt_dm_take
    mov rsi, r10
    mov rdi, r11
    sub rsi, r8
    sbb rdi, r9
    jb .Lrt_dm_skip
.Lrt_dm_take:
    sub r10, r8
    sbb r11, r9
    or rax, 1
.Lrt_dm_skip:
    dec rcx
    jnz .Lrt_dm_loop
    ret

# same registers as above. also clobbers r12
rt_sdivmod128:
    xor r12d, r12d
    test rdx, rdx
    jns .Lrt_sd_a
    neg rdx
    neg rax
    sbb rdx, 0
    or r12d, 1
.Lrt_sd_a:
    test r9, r9
    jns .Lrt_sd_b
    neg r9
    neg r8
    sbb r9, 0
    or r12d, 2
.Lrt_sd_b:
    call rt_udivmod128
    test r12d, 1
    jz .Lrt_sd_r
    neg r11
    neg r10
    sbb r11, 0
.Lrt_sd_r:
    mov ecx, r12d
    shr ecx, 1
    xor ecx, r12d
    test ecx, 1
    jz .Lrt_sd_q
    neg rdx
    neg rax
    sbb rdx, 0
.Lrt_sd_q:
    ret

# in: rdx:rax. clobbers r8 r9 r10 r11 r12 r13 and friends
rt_print_u128:
    sub rsp, 48
    lea r13, [rsp + 47]
    mov byte ptr [r13], 10
    mov r8d, 10
    xor r9d, r9d
.Lrt_u128_loop:
    call rt_udivmod128
    add r10b, 48
    dec r13
    mov byte ptr [r13], r10b
    mov r12, rax
    or r12, rdx
    jnz .Lrt_u128_loop
    lea rdx, [rsp + 48]
    sub rdx, r13
    sub rdx, r15
    mov rsi, r13
    mov edi, 1
    mov eax, 1
    syscall
    add rsp, 48
    ret

rt_print_i128:
    test rdx, rdx
    jns rt_print_u128
    push rax
    push rdx
    lea rsi, [rip + rt_minus]
    mov edx, 1
    mov edi, 1
    mov eax, 1
    syscall
    pop rdx
    pop rax
    neg rdx
    neg rax
    sbb rdx, 0
    jmp rt_print_u128
)";

const char* IO_RUNTIME = R"(
rt_open:
    mov rcx, qword ptr [rdi]
    cmp rcx, 4095
    ja .Lrt_open_long
    push rbp
    mov rbp, rsp
    sub rsp, 4112
    mov rdx, rsi
    lea rsi, [rdi + 8]
    mov rdi, rsp
    rep movsb
    mov byte ptr [rdi], 0
    mov rdi, rsp
    mov rsi, rdx
    mov edx, 420
    mov eax, 2
    syscall
    leave
    ret
.Lrt_open_long:
    mov rax, -36
    ret

rt_close:
    mov eax, 3
    syscall
    ret

rt_writes:
    mov rdx, qword ptr [rsi]
    add rsi, 8
    mov eax, 1
    syscall
    ret
)";

const char* READ_RUNTIME = R"(
rt_readline:
    push rbp
    mov rbp, rsp
    sub rsp, 65536
    mov r12, rdi
    xor r13d, r13d
.Lrt_rl_loop:
    cmp r13, 65535
    jae .Lrt_rl_done
    mov rdi, r12
    lea rsi, [rsp + r13]
    mov edx, 1
    xor eax, eax
    syscall
    cmp rax, 1
    jne .Lrt_rl_done
    inc r13
    cmp byte ptr [rsp + r13 - 1], 10
    jne .Lrt_rl_loop
.Lrt_rl_done:
    lea rdi, [r13 + 8]
    call rt_alloc
    mov qword ptr [rax], r13
    lea rdi, [rax + 8]
    mov r8, rax
    mov rsi, rsp
    mov rcx, r13
    rep movsb
    mov rax, r8
    leave
    ret
)";

const char* RODATA = R"(
.section .rodata
rt_minus: .ascii "-"
rt_bool_txt: .ascii "#f\n#t\n"
rt_trap_msg: .ascii "rill: no pattern matched\n"
rt_div_msg: .ascii "rill: division by zero\n"
)";

const char* HEAP_RUNTIME = R"(
# bump allocator over mmap. in: rdi bytes. out: rax pointer. clobbers most registers
rt_alloc:
    add rdi, 15
    and rdi, -16
    mov rax, qword ptr [rip + rt_heap_cur]
    lea rdx, [rax + rdi]
    cmp rdx, qword ptr [rip + rt_heap_end]
    ja .Lrt_al_grow
    mov qword ptr [rip + rt_heap_cur], rdx
    ret
.Lrt_al_grow:
    mov rsi, rdi
    cmp rsi, 1048576
    jae .Lrt_al_big
    mov esi, 1048576
.Lrt_al_big:
    add rsi, 4095
    and rsi, -4096
    push rsi
    push rdi
    xor edi, edi
    mov edx, 3
    mov r10d, 34
    mov r8, -1
    xor r9d, r9d
    mov eax, 9
    syscall
    pop rdi
    pop rsi
    cmp rax, -4095
    jae rt_oom
    lea rdx, [rax + rdi]
    lea rcx, [rax + rsi]
    mov qword ptr [rip + rt_heap_cur], rdx
    mov qword ptr [rip + rt_heap_end], rcx
    ret

rt_oom:
    mov edi, 2
    lea rsi, [rip + rt_oom_msg]
    mov edx, 20
    mov eax, 1
    syscall
    mov edi, 1
    mov eax, 60
    syscall

rt_bounds:
    mov edi, 2
    lea rsi, [rip + rt_bounds_msg]
    mov edx, 25
    mov eax, 1
    syscall
    mov edi, 1
    mov eax, 60
    syscall

rt_negcount:
    mov edi, 2
    lea rsi, [rip + rt_neg_msg]
    mov edx, 21
    mov eax, 1
    syscall
    mov edi, 1
    mov eax, 60
    syscall

rt_lenerr:
    mov edi, 2
    lea rsi, [rip + rt_len_msg]
    mov edx, 35
    mov eax, 1
    syscall
    mov edi, 1
    mov eax, 60
    syscall

.section .rodata
rt_oom_msg: .ascii "rill: out of memory\n"
rt_neg_msg: .ascii "rill: negative count\n"
rt_bounds_msg: .ascii "rill: index out of range\n"
rt_len_msg: .ascii "rill: lists have different lengths\n"
.section .bss
.balign 8
rt_heap_cur: .skip 8
rt_heap_end: .skip 8
.text
)";

bool wide(const IrTy& t) { return !t.is_bool && t.width > 64; }

class Gen {
public:
    explicit Gen(const Module& m) : m_(m) {}

    bool run(std::string& out) {
        out_ += ".intel_syntax noprefix\n.text\n.globl _start\n_start:\n    xor r15d, r15d\n    call rl_main\n    ud2\n";
        for (size_t i = 0; i < m_.fns.size(); ++i) function(static_cast<int>(i));
        out_ += RUNTIME;
        if (uses_heap()) out_ += HEAP_RUNTIME;
        if (uses_any({Op::Open, Op::Close, Op::WriteS})) out_ += IO_RUNTIME;
        if (uses_any({Op::ReadLine})) out_ += READ_RUNTIME;
        out_ += RODATA;
        for (size_t i = 0; i < m_.strings.size(); ++i) {
            out_ += ".Lstr" + std::to_string(i) + ": .byte ";
            for (unsigned char c : m_.strings[i]) out_ += std::to_string(static_cast<int>(c)) + ", ";
            out_ += "10\n";
            out_ += ".Lsv" + std::to_string(i) + ": .quad " + std::to_string(m_.strings[i].size()) + "\n";
            if (!m_.strings[i].empty()) {
                out_ += ".byte ";
                for (size_t k = 0; k < m_.strings[i].size(); ++k) {
                    if (k) out_ += ", ";
                    out_ += std::to_string(static_cast<int>(static_cast<unsigned char>(m_.strings[i][k])));
                }
                out_ += "\n";
            }
        }
        if (!m_.globals.empty()) {
            out_ += ".section .bss\n.balign 16\n";
            for (size_t i = 0; i < m_.globals.size(); ++i)
                out_ += ".Lg" + std::to_string(i) + ": .skip 16\n";
        }
        out_ += ".section .note.GNU-stack,\"\",@progbits\n";
        out = std::move(out_);
        return true;
    }

private:
    void line(const std::string& s) { out_ += "    " + s + "\n"; }

    std::string mem(int v, size_t up) const {
        return "qword ptr [rbp - " + std::to_string(off_[static_cast<size_t>(v)] - up) + "]";
    }
    std::string slot(int v) const { return mem(v, 0); }
    std::string hi(int v) const { return mem(v, 8); }

    void load(const char* reg, int v) { line(std::string("mov ") + reg + ", " + slot(v)); }
    void loadh(const char* reg, int v) { line(std::string("mov ") + reg + ", " + hi(v)); }
    void store(int v) { line("mov " + slot(v) + ", rax"); }
    void store2(int v) {
        store(v);
        line("mov " + hi(v) + ", rdx");
    }

    static std::string fn_label(int fi) { return fi == 0 ? "rl_main" : "rl_f_" + std::to_string(fi); }
    std::string block_label(int b) const { return ".Lf" + std::to_string(fi_) + "_b" + std::to_string(b); }

    void normalize(const IrTy& t) {
        if (t.is_bool) { line("and rax, 1"); return; }
        if (t.width >= 64) return;
        std::string sh = std::to_string(64 - t.width);
        line("shl rax, " + sh);
        line(std::string(t.sign ? "sar" : "shr") + " rax, " + sh);
    }

    void normalize_hi(const IrTy& t) {
        if (t.width >= 128) return;
        std::string sh = std::to_string(128 - t.width);
        line("shl rdx, " + sh);
        line(std::string(t.sign ? "sar" : "shr") + " rdx, " + sh);
    }

    void function(int fi) {
        const Function& f = m_.fns[static_cast<size_t>(fi)];
        fi_ = fi;
        cf_ = &f;
        off_.assign(f.vregs.size(), 0);
        size_t total = 0;
        for (size_t i = 0; i < f.vregs.size(); ++i) {
            total += wide(f.vregs[i]) ? 16 : 8;
            off_[i] = total;
        }
        out_ += "\n" + fn_label(fi) + ":  # " + f.name + "\n";
        line("push rbp");
        line("mov rbp, rsp");
        line("sub rsp, " + std::to_string((total + 15) / 16 * 16));
        int w = 0;
        for (int i = 0; i < f.nparams; ++i) {
            line("mov rax, qword ptr [rbp + " + std::to_string(16 + 8 * w) + "]");
            store(i);
            if (wide(f.vregs[static_cast<size_t>(i)])) {
                line("mov rax, qword ptr [rbp + " + std::to_string(16 + 8 * (w + 1)) + "]");
                line("mov " + hi(i) + ", rax");
                w += 2;
            } else {
                w += 1;
            }
        }
        for (size_t b = 0; b < f.blocks.size(); ++b) {
            out_ += block_label(static_cast<int>(b)) + ":\n";
            for (const Instr& in : f.blocks[b].code) instr(in);
            terminator(f.blocks[b]);
        }
    }

    void call(const Instr& in) {
        size_t words = 0;
        for (size_t i = in.args.size(); i-- > 0;) {
            int a = in.args[i];
            if (wide(cf_->vregs[static_cast<size_t>(a)])) {
                line("push " + hi(a));
                words += 1;
            }
            line("push " + slot(a));
            words += 1;
        }
        line("call " + fn_label(static_cast<int>(in.imm)));
        if (words) line("add rsp, " + std::to_string(8 * words));
        if (in.dst < 0) return;
        if (wide(in.ty)) store2(in.dst);
        else store(in.dst);
    }

    void global(const Instr& in) {
        std::string at = ".Lg" + std::to_string(static_cast<size_t>(in.imm));
        std::string lo_mem = "qword ptr [rip + " + at + "]";
        std::string hi_mem = "qword ptr [rip + " + at + " + 8]";
        bool w = wide(in.ty);
        if (in.op == Op::LoadG) {
            line("mov rax, " + lo_mem);
            if (w) {
                line("mov rdx, " + hi_mem);
                store2(in.dst);
            } else {
                store(in.dst);
            }
            return;
        }
        load("rax", in.args[0]);
        line("mov " + lo_mem + ", rax");
        if (w) {
            loadh("rax", in.args[0]);
            line("mov " + hi_mem + ", rax");
        }
    }

    static bool is_list_op(Op op) {
        return op == Op::StrAddr || op == Op::PrintS || op == Op::SLoad || op == Op::StrEq ||
               op == Op::Alloc || op == Op::LLen || op == Op::LLoad || op == Op::LStore ||
               op == Op::PrintCh;
    }

    bool uses_heap() const {
        for (const Function& f : m_.fns)
            for (const Block& b : f.blocks)
                if (b.term == Term::Trap && b.to == 2) return true;
        for (const Function& f : m_.fns)
            for (const Block& b : f.blocks)
                for (const Instr& in : b.code)
                    if (in.op == Op::ReadLine || in.op == Op::SLoad || in.op == Op::Alloc || in.op == Op::LLen || in.op == Op::LLoad ||
                        in.op == Op::LStore || in.op == Op::RawAlloc)
                        return true;
        return false;
    }

    void list_op(const Instr& in) {
        bool w = wide(in.ty);
        switch (in.op) {
            case Op::Alloc:
                load("rcx", in.args[0]);
                line("mov rax, rcx");
                line("shr rax, 56");
                line("jnz rt_oom");
                line("mov rdi, rcx");
                line(w ? "shl rdi, 4" : "shl rdi, 3");
                line("add rdi, 8");
                line("push rcx");
                line("call rt_alloc");
                line("pop rcx");
                line("mov qword ptr [rax], rcx");
                store(in.dst);
                return;
            case Op::StrAddr:
                line("lea rax, [rip + .Lsv" + std::to_string(static_cast<size_t>(in.imm)) + "]");
                store(in.dst);
                return;
            case Op::PrintS:
                load("rsi", in.args[0]);
                line("mov rdx, qword ptr [rsi]");
                line("add rsi, 8");
                line("mov edi, 1");
                line("mov eax, 1");
                line("syscall");
                line("push 10");
                line("mov rsi, rsp");
                line("mov edx, 1");
                line("mov edi, 1");
                line("mov eax, 1");
                line("syscall");
                line("add rsp, 8");
                return;
            case Op::SLoad:
                load("rsi", in.args[0]);
                load("rcx", in.args[1]);
                line("cmp rcx, qword ptr [rsi]");
                line("jae rt_bounds");
                line("movzx eax, byte ptr [rsi + rcx + 8]");
                store(in.dst);
                return;
            case Op::StrEq: {
                std::string done = ".Lq" + std::to_string(lbl_++);
                load("rsi", in.args[0]);
                load("rdi", in.args[1]);
                line("mov rcx, qword ptr [rsi]");
                line("xor eax, eax");
                line("cmp rcx, qword ptr [rdi]");
                line("jne " + done);
                line("add rsi, 8");
                line("add rdi, 8");
                line("test rcx, rcx");
                line("repe cmpsb");
                line("sete al");
                out_ += done + ":\n";
                store(in.dst);
                return;
            }
            case Op::LLen:
                load("rax", in.args[0]);
                line("mov rax, qword ptr [rax]");
                store(in.dst);
                return;
            case Op::LLoad:
            case Op::LStore:
                load("rsi", in.args[0]);
                load("rcx", in.args[1]);
                line("cmp rcx, qword ptr [rsi]");
                line("jae rt_bounds");
                line(w ? "shl rcx, 4" : "shl rcx, 3");
                line("lea rsi, [rsi + rcx + 8]");
                if (in.op == Op::LLoad) {
                    line("mov rax, qword ptr [rsi]");
                    if (w) {
                        line("mov rdx, qword ptr [rsi + 8]");
                        store2(in.dst);
                    } else {
                        store(in.dst);
                    }
                } else {
                    load("rax", in.args[2]);
                    line("mov qword ptr [rsi], rax");
                    if (w) {
                        loadh("rax", in.args[2]);
                        line("mov qword ptr [rsi + 8], rax");
                    }
                }
                return;
            case Op::PrintCh:
                line("push " + std::to_string(static_cast<unsigned long long>(in.imm)));
                line("mov rsi, rsp");
                line("mov edx, 1");
                line("mov edi, 1");
                line("mov eax, 1");
                line("syscall");
                line("add rsp, 8");
                return;
            default:
                return;
        }
    }

    static bool is_io_op(Op op) {
        return op == Op::Open || op == Op::Close || op == Op::ReadLine || op == Op::WriteS;
    }

    bool uses_any(std::initializer_list<Op> ops) const {
        for (const Function& f : m_.fns)
            for (const Block& b : f.blocks)
                for (const Instr& in : b.code)
                    for (Op o : ops)
                        if (in.op == o) return true;
        return false;
    }

    void io_op(const Instr& in) {
        switch (in.op) {
            case Op::Open:
                load("rdi", in.args[0]);
                line("mov esi, " + std::to_string(static_cast<unsigned long long>(in.imm)));
                line("call rt_open");
                break;
            case Op::Close:
                load("rdi", in.args[0]);
                line("call rt_close");
                break;
            case Op::ReadLine:
                load("rdi", in.args[0]);
                line("call rt_readline");
                break;
            default:
                load("rdi", in.args[0]);
                load("rsi", in.args[1]);
                line("call rt_writes");
                break;
        }
        store(in.dst);
    }

    void system_op(const Instr& in) {
        if (in.op == Op::RawAlloc) {
            load("rdi", in.args[0]);
            line("mov rax, rdi");
            line("shr rax, 40");
            line("jnz rt_oom");
            line("call rt_alloc");
        } else if (in.op == Op::RawLoad) {
            load("rdi", in.args[0]);
            line("movzx eax, byte ptr [rdi]");
        } else if (in.op == Op::RawStore) {
            load("rdi", in.args[0]);
            load("rax", in.args[1]);
            line("mov byte ptr [rdi], al");
        } else {
            static const char* regs[] = {"rdi", "rsi", "rdx", "r10", "r8", "r9"};
            for (size_t i = 1; i < in.args.size(); ++i) load(regs[i - 1], in.args[i]);
            load("rax", in.args[0]);
            line("syscall");
        }
        store(in.dst);
    }

    void instr(const Instr& in) {
        if (in.op == Op::Call) { call(in); return; }
        if (in.op == Op::LoadG || in.op == Op::StoreG) { global(in); return; }
        if (is_list_op(in.op)) { list_op(in); return; }
        if (is_io_op(in.op)) { io_op(in); return; }
        if (in.op == Op::RawAlloc || in.op == Op::RawStore || in.op == Op::RawLoad || in.op == Op::Invoke) { system_op(in); return; }
        if (wide(in.ty)) { wide_instr(in); return; }

        const IrTy& t = in.ty;
        switch (in.op) {
            case Op::Const:
                line("movabs rax, " + std::to_string(static_cast<unsigned long long>(in.imm)));
                store(in.dst);
                return;
            case Op::Copy:
                load("rax", in.args[0]);
                store(in.dst);
                return;
            case Op::Neg:
                load("rax", in.args[0]);
                line("neg rax");
                normalize(t);
                store(in.dst);
                return;
            case Op::Print:
            case Op::PrintN:
                load("rdi", in.args[0]);
                if (in.op == Op::PrintN) line("mov r15d, 1");
                line(t.is_bool ? "call rt_print_b" : t.sign ? "call rt_print_i" : "call rt_print_u");
                if (in.op == Op::PrintN) line("xor r15d, r15d");
                return;
            case Op::PrintStr:
                line("lea rsi, [rip + .Lstr" + std::to_string(static_cast<size_t>(in.imm)) + "]");
                line("mov edx, " + std::to_string(m_.strings[static_cast<size_t>(in.imm)].size() + 1));
                line("mov edi, 1");
                line("mov eax, 1");
                line("syscall");
                return;
            default:
                break;
        }

        load("rax", in.args[0]);
        load("rcx", in.args[1]);
        switch (in.op) {
            case Op::Add: line("add rax, rcx"); break;
            case Op::Sub: line("sub rax, rcx"); break;
            case Op::Mul: line("imul rax, rcx"); break;
            case Op::And: line("and rax, rcx"); break;
            case Op::Shl: line("shl rax, cl"); break;
            case Op::Shr: line(t.sign ? "sar rax, cl" : "shr rax, cl"); break;
            case Op::Div:
            case Op::Rem:
                if (t.sign) {
                    line("test rcx, rcx");
                    line("jz rt_divzero");
                    line("cqo");
                    {
                        int lb = lbl_++;
                        std::string ok = ".Ld" + std::to_string(lb) + "a";
                        std::string done = ".Ld" + std::to_string(lb) + "b";
                        line("cmp rcx, -1");
                        line("jne " + ok);
                        line(in.op == Op::Rem ? "xor edx, edx" : "neg rax");
                        line("jmp " + done);
                        out_ += ok + ":\n";
                        line("idiv rcx");
                        out_ += done + ":\n";
                    }
                } else {
                    line("xor edx, edx");
                    line("test rcx, rcx");
                    line("jz rt_divzero");
                    line("div rcx");
                }
                if (in.op == Op::Rem) line("mov rax, rdx");
                break;
            case Op::Lt:
            case Op::Gt:
            case Op::Eq: {
                const char* cc = in.op == Op::Eq ? "e"
                               : in.op == Op::Lt ? (t.sign ? "l" : "b")
                                                 : (t.sign ? "g" : "a");
                line("cmp rax, rcx");
                line(std::string("set") + cc + " al");
                line("movzx eax, al");
                store(in.dst);
                return;
            }
            default:
                break;
        }
        normalize(t);
        store(in.dst);
    }

    void wide_instr(const Instr& in) {
        const IrTy& t = in.ty;
        switch (in.op) {
            case Op::Const:
                line("movabs rax, " + std::to_string(static_cast<unsigned long long>(in.imm)));
                store(in.dst);
                line("movabs rax, " + std::to_string(static_cast<unsigned long long>(in.imm >> 64)));
                line("mov " + hi(in.dst) + ", rax");
                return;
            case Op::Copy:
                load("rax", in.args[0]);
                loadh("rdx", in.args[0]);
                store2(in.dst);
                return;
            case Op::Neg:
                load("rax", in.args[0]);
                loadh("rdx", in.args[0]);
                line("neg rdx");
                line("neg rax");
                line("sbb rdx, 0");
                normalize_hi(t);
                store2(in.dst);
                return;
            case Op::Print:
            case Op::PrintN:
                load("rax", in.args[0]);
                loadh("rdx", in.args[0]);
                if (in.op == Op::PrintN) line("mov r15d, 1");
                line(t.sign ? "call rt_print_i128" : "call rt_print_u128");
                if (in.op == Op::PrintN) line("xor r15d, r15d");
                return;
            case Op::Lt:
            case Op::Gt: {
                int x = in.op == Op::Lt ? in.args[0] : in.args[1];
                int y = in.op == Op::Lt ? in.args[1] : in.args[0];
                load("rax", x);
                loadh("rdx", x);
                line("cmp rax, " + slot(y));
                line("sbb rdx, " + hi(y));
                line(t.sign ? "setl al" : "setb al");
                line("movzx eax, al");
                store(in.dst);
                return;
            }
            case Op::Eq:
                load("rax", in.args[0]);
                line("xor rax, " + slot(in.args[1]));
                loadh("rdx", in.args[0]);
                line("xor rdx, " + hi(in.args[1]));
                line("or rax, rdx");
                line("sete al");
                line("movzx eax, al");
                store(in.dst);
                return;
            case Op::Add:
            case Op::Sub: {
                bool add = in.op == Op::Add;
                load("rax", in.args[0]);
                loadh("rdx", in.args[0]);
                line(std::string(add ? "add" : "sub") + " rax, " + slot(in.args[1]));
                line(std::string(add ? "adc" : "sbb") + " rdx, " + hi(in.args[1]));
                break;
            }
            case Op::And:
                load("rax", in.args[0]);
                loadh("rdx", in.args[0]);
                line("and rax, " + slot(in.args[1]));
                line("and rdx, " + hi(in.args[1]));
                break;
            case Op::Mul:
                load("rax", in.args[0]);
                line("mul " + slot(in.args[1]));
                line("mov r8, rax");
                line("mov r9, rdx");
                load("rax", in.args[0]);
                line("imul rax, " + hi(in.args[1]));
                line("add r9, rax");
                loadh("rax", in.args[0]);
                line("imul rax, " + slot(in.args[1]));
                line("add r9, rax");
                line("mov rax, r8");
                line("mov rdx, r9");
                break;
            case Op::Shl:
            case Op::Shr: {
                int n = lbl_++;
                std::string skip = ".Lw" + std::to_string(n);
                load("rcx", in.args[1]);
                load("rax", in.args[0]);
                loadh("rdx", in.args[0]);
                if (in.op == Op::Shl) {
                    line("shld rdx, rax, cl");
                    line("shl rax, cl");
                    line("test cl, 64");
                    line("jz " + skip);
                    line("mov rdx, rax");
                    line("xor eax, eax");
                } else {
                    line("shrd rax, rdx, cl");
                    line(t.sign ? "sar rdx, cl" : "shr rdx, cl");
                    line("test cl, 64");
                    line("jz " + skip);
                    line("mov rax, rdx");
                    if (t.sign) line("sar rdx, 63");
                    else line("xor edx, edx");
                }
                out_ += skip + ":\n";
                break;
            }
            case Op::Div:
            case Op::Rem:
                load("rax", in.args[0]);
                loadh("rdx", in.args[0]);
                load("r8", in.args[1]);
                loadh("r9", in.args[1]);
                line("mov rcx, r8");
                line("or rcx, r9");
                line("jz rt_divzero");
                line(t.sign ? "call rt_sdivmod128" : "call rt_udivmod128");
                if (in.op == Op::Rem) {
                    line("mov rax, r10");
                    line("mov rdx, r11");
                }
                break;
            default:
                return;
        }
        normalize_hi(t);
        store2(in.dst);
    }

    void terminator(const Block& b) {
        switch (b.term) {
            case Term::Jmp:
                line("jmp " + block_label(b.to));
                break;
            case Term::Br:
                load("rax", b.val);
                line("test rax, rax");
                line("jnz " + block_label(b.to));
                line("jmp " + block_label(b.other));
                break;
            case Term::Ret:
                if (b.val >= 0) {
                    load("rax", b.val);
                    if (wide(cf_->vregs[static_cast<size_t>(b.val)])) loadh("rdx", b.val);
                }
                line("leave");
                line("ret");
                break;
            case Term::Exit:
                load("rdi", b.val);
                line("mov eax, 60");
                line("syscall");
                break;
            case Term::Trap:
                line(b.to == 1 ? "jmp rt_lenerr" : b.to == 2 ? "jmp rt_negcount" : "jmp rt_trap");
                break;
            case Term::None:
                line("ud2");
                break;
        }
    }

    const Module& m_;
    const Function* cf_ = nullptr;
    std::vector<size_t> off_;
    std::string out_;
    int fi_ = 0;
    int lbl_ = 0;
};

}

bool codegen_x86(const Module& m, std::string& asm_text, std::string& error) {
    (void)error;
    return Gen(m).run(asm_text);
}

}
