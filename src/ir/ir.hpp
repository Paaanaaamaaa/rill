#pragma once
#include <string>
#include <vector>
#include "common/num.hpp"

namespace rill {

struct IrTy {
    int width = 64;
    bool sign = true;
    bool is_bool = false;
    bool operator==(const IrTy&) const = default;
};

std::string ty_str(const IrTy& t);

enum class Op {
    Const, Copy,
    Add, Sub, Mul, Div, Rem, And, Shl, Shr, Neg,
    Lt, Gt, Eq,
    Call, Print, PrintStr,
    LoadG, StoreG,
    Alloc, LLen, LLoad, LStore, PrintN, PrintCh,
    StrAddr, PrintS, SLoad, StrEq,
    Open, Close, ReadLine, WriteS,
    RawAlloc, RawStore, RawLoad, Invoke
};

struct Instr {
    Op op = Op::Copy;
    int dst = -1;           
    IrTy ty;                
    std::vector<int> args;  
    u128 imm = 0;           
};

enum class Term { None, Jmp, Br, Ret, Exit, Trap };

struct Block {
    std::vector<Instr> code;
    Term term = Term::None;
    int val = -1;    
    int to = -1;     
    int other = -1;  
};

struct Function {
    std::string name;
    std::vector<IrTy> vregs;  
    int nparams = 0;          
    bool has_ret = false;
    IrTy ret;
    std::vector<Block> blocks;
};

struct Module {
    std::vector<Function> fns;  
    std::vector<std::string> strings;
    std::vector<IrTy> globals;  
};

std::string ir_dump(const Module& m);

}  
