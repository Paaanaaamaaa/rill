# The Rill Programming Language: Reference and Implementation Overview

A formal description of the language and of its compiler, as implemented at the time of writing.

## 1. Introduction

Rill is a statically typed, compiled programming language for Linux on the x86-64 architecture. Its source files bear the extension `.rill`, and its compiler is the executable `rill`. The compiler is implemented in C++20 without external dependencies and produces statically linked executables that require neither a C library nor any shared object at run time.

The language is deliberately dense and symbolic. It draws on the array-programming tradition of APL and J and on the pattern-matching tradition of Haskell. It possesses only seven keywords, and it contains neither `if`, `else`, `while`, `let` nor `print`. Every construct that other languages express with such words is expressed in Rill by an operator or by a pattern.

This document describes the language as it presently compiles. Constructs that parse but are not yet compiled are listed explicitly in Section 14.

## 2. Design Principles

1. **Right-to-left evaluation without precedence.** Every verb takes as its right argument the entire expression to its right.
2. **Symbols in place of words.** Operators carry the meaning that keywords carry elsewhere.
3. **Arbitrary-width integers.** Any width from one to 128 bits is a first-class type, including `i67` and `u67`.
4. **Lazy infinite sequences.** Streams may be unbounded; the compiler fuses a pipeline over a stream into a single loop in which no list is materialised.
5. **Pattern matching as the sole branching construct.** A function is a sequence of clauses, and a conditional is a match.

## 3. Lexical Structure

### 3.1 Source text and comments

Source text is ASCII. A comment begins with `%%` and extends to the end of the line. The sequence `%%` always begins a comment and is never read as two modulus operators.

### 3.2 Layout

Blocks are delimited by indentation. The compiler inserts indent and dedent tokens according to the leading spaces of each line. The following rules apply.

- Tab characters are an error; indentation must consist of spaces.
- Blank lines and lines containing only a comment are ignored.
- Line breaks inside parentheses, brackets and braces are ignored, so an expression may continue across lines.
- A dedent to a column that matches no enclosing level is an error.

### 3.3 Tokens

Operators are recognised by maximal munch: the longest matching operator is always chosen. Consequently `<~!` is a single token, and the text `a<~b` is always a binding. A space must be written where the alternative reading is intended.

Identifiers begin with a letter or underscore and continue with letters, digits and underscores. The seven keywords are `orbit`, `fixpoint`, `quiesce`, `alloc`, `store`, `load` and `invoke`. The identifiers `bool` and `str`, and any identifier of the form `i` or `u` followed by digits (such as `i5` or `u67`), are reserved as type names.

Integer literals are sequences of decimal digits. String literals are enclosed in double quotes, occupy a single line, and admit the escapes `\n`, `\r`, `\t`, `\"`, `\\` and `\0`. The boolean literals are `#t` and `#f`; they are recognised only when the character following is not a letter, digit or underscore. Thus `10#fib` denotes the take operator applied to the name `fib`.

### 3.4 Operator inventory

| Operator | Role |
| --- | --- |
| `<~` , `<~!` , `~!` | immutable binding, mutable binding, assignment |
| `::` , `=>` | clause head, clause result |
| \`? | `,`\|\` |
| `+ - * / % & << >>` | arithmetic and bitwise operations |
| `< > =` | comparisons |
| `#` , `@` | length and take; indexing |
| `/` , `~` (adverbs) | fold; self-application |
| `>>!` | print, or write to a descriptor |
| `<?` , `@?` , `!?` | read, open, close |
| `..` | ranges and streams |

## 4. Evaluation Model

### 4.1 Verbs

A verb with an operand on its left is dyadic; otherwise it is monadic. Hence `-x` denotes negation and `a-b` denotes subtraction. A verb takes as its right argument everything that follows it on the line. The expression `2*3+4` therefore means `2*(3+4)` and yields 14. The compiler evaluates the right operand first, preserving the direction in which the program is read.

### 4.2 Adverbs

An adverb modifies the verb that it touches. The adverb `/` folds, so that `+/` is summation; the adverb `~` applies a verb to its single argument twice, so that `*~` squares. An adverb must be written without intervening space. Written with spaces, `/` is division.

### 4.3 Juxtaposition

Placing atoms adjacent to one another forms either a call or a list, as determined by the first atom.

- If it names a function, the form is a call. When the argument count equals the function's arity the call is direct; when the function takes one argument and several are supplied, the arguments are gathered into a list.
- Otherwise the form is a list (a strand), as in `1 2 3`.

Juxtaposition binds more tightly than any verb. The expression `f x + 1` is accordingly `(f x) + 1`. Parentheses are required to apply a verb before a call, as in `sum (10 # s)`.

## 5. Types

### 5.1 Scalar types

The scalar types are the signed integers `i1` through `i128`, the unsigned integers `u1` through `u128`, `bool`, and `str`. Integer arithmetic wraps: `250 + 10` in `u8` yields 4, and `127 + 1` in `i8` yields −128.

### 5.2 Compound types

The type `[T]` denotes a list of elements of type `T`, and `[T..]` denotes a stream. The language is of rank one: lists of lists are not supported.

### 5.3 Inference

An integer literal carries no width of its own. It assumes the type demanded by its context, and where no context constrains it, the type `i64`. After inference the compiler verifies that every literal fits its final type; `300` in a `u8` context is an error.

Types never mix implicitly. The sum of an `i67` and an `i64` is a type error, and no conversion operator yet exists.

### 5.4 Annotations

A binding may be annotated, and a function may be given a signature on the line preceding its clauses.

```
x : i67 <~ 5
fact : u67 => u67
add : i32 i32 => i32
sum : [i64] => i64
```

Without a signature a function is monomorphic: a single type is inferred for all of its uses.

## 6. Bindings

```
limit <~ 10      %% immutable
count <~! 0      %% mutable
count ~! count + 1
```

The right-hand side is resolved before the name is introduced, so `x <~ x` reads the enclosing `x`. Assignment with `~!` requires a name declared with `<~!`. Redefinition of a name within a single scope is an error, whereas shadowing an outer name is permitted. Function definitions are hoisted within their scope; plain bindings are sequential.

A function may read and assign top-level names. Such names are stored in static memory, initially zero, and are shared between the main program and all functions.

## 7. Functions and Pattern Matching

### 7.1 Clauses

A function is a name followed by one or more clauses. Further clauses appear on subsequent indented lines. Every clause of a function must contain the same number of patterns. A pattern is an integer, boolean or string literal, a name, or the wildcard `_`.

```
fact :: 0 => 1
     :: n => n * fact (n - 1)

bump :: n =>
    count ~! count + n
    count
```

Clauses are tried in order. If none matches, the program terminates with the diagnostic `rill: no pattern matched` and exit status 1. The compiler does not yet verify exhaustiveness.

### 7.2 The match expression

```
kind :: s => s ?| "a" => 1 | "b" => 2 | _ => 0
```

The operator `?|` applies to the noun immediately to its left. Matching on a comparison therefore requires parentheses: `(n > 9) ?| #t => "big" | #f => "small"`. Further arms may continue on indented lines beginning with `|`.

## 8. Lists

A list is created by a strand (`1 2 3`), by a literal `[1,2,3]`, or by an inclusive range `[a..b]`, which is empty when `b` is less than `a`. Ranges of integers wider than 64 bits and ranges with a step are not yet compiled.

| Expression | Meaning |
| --- | --- |
| `a + 10`, `10 + a` | a scalar is broadcast across the list |
| `a * b` | two lists are combined element-wise; unequal lengths terminate the program |
| `a < 2` | comparisons yield a list of booleans |
| `*~ a`, `-a` | element-wise square and negation |
| `+/ a`, `-/ a`, `*/ a` | right folds; the empty list yields 0, 0 and 1 respectively |
| `#a` | length |
| `a @ i` | element at index `i`, with bounds checking |
| `n # a` | the first `n` elements; `n # 7` yields `n` copies |

A negative count in `n # x` terminates the program with `rill: negative count`.

## 9. Streams and the `orbit` Keyword

### 9.1 Sources

The expression `[a..]` denotes the infinite stream a, a+1, a+2, and so on; `[a,b..]` denotes the stream with step `b - a`. A stream is never stored. It may be bound to a name, in which case the compiler retains only its description, and every use replays the generator from the beginning.

### 9.2 Orbits

The keyword `orbit` declares a stream defined by an initial state and a step.

```
orbit fib <~ 0 1 => (a b) => b (a+b)
```

The form is `orbit name <~ seed => state => step`. The stream yields the first state value; all state values are updated simultaneously, so that `(a b) => b a` exchanges them.

### 9.3 Stages and consumers

A stream may be negated, squared with `*~`, or combined with a plain value on either side. It is consumed by `n # stream`, which produces a list of `n` items. The folds `+/` and `*/` applied directly to `n # stream` are fused with the generator into a single loop, so that

```
>>! +/ 10 # *~ [1,3..]
```

sums the squares of the first ten odd numbers without allocating a list. Zipping two streams is not supported, and a stream may exist only in the function that created it.

## 10. The `fixpoint` and `quiesce` Keywords

The expression `fixpoint f x` applies the one-argument function `f` repeatedly, beginning with `x`, until a value `y` satisfies `f y = y`, and yields `y`. The function must map a type to itself, and the type must be an integer or `bool`. There is no iteration limit; a function that never settles causes the program not to terminate. The operand binds as a strand, so `(fixpoint f n) + 1` requires parentheses.

The expression `quiesce n` terminates the program with exit status `n`. A program that reaches the end of its text exits with status 0.

## 11. Strings

A string is an immutable sequence of bytes. Strings may be compared with `=`, measured with `#`, indexed with `@` (yielding a `u8`, bounds-checked), printed, matched as patterns, and passed to and returned from functions. Concatenation, slicing and conversion to numbers are not provided.

## 12. Input and Output

File descriptors are ordinary `i64` values; 0, 1 and 2 denote standard input, output and error.

| Form | Meaning |
| --- | --- |
| `>>! v` | print a number, boolean, string or list, followed by a newline |
| `<? fd` | read one line from `fd` as a string, including any trailing newline; the empty string signals end of input |
| `mode @? path` | open a file; `mode` is the literal `"r"`, `"w"` or `"a"`; yields a descriptor, or a negative number on failure |
| `fd >>! s` | write the string `s` to `fd` without adding a newline; yields the byte count |
| `!? fd` | close `fd` |

A list is printed on a single line with its elements separated by spaces.

## System access

| Form | Meaning |
| --- | --- |
| `alloc n` | reserve `n` zeroed bytes; yields the address as an `i64` |
| `store addr byte` | store the low 8 bits of `byte` at `addr` |
| `load addr` | read the byte at `addr`; yields 0 to 255 as an `i64` |
| `invoke nr a b ...` | Linux system call `nr` with up to six `i64` arguments; yields the result |

Arguments are atoms, so compound ones need parentheses. These forms bind tighter than verbs: `load p + 1` is `(load p) + 1`. None of these is checked: a bad address crashes the program. See `examples/server.rill`.

## 13. The Compiler

### 13.1 Invocation

```
rill file.rill -o program
rill --tokens|--ast|--sema|--types|--ir|--asm file.rill
```

The flags expose each intermediate stage and are used by the test suite.

### 13.2 Pipeline

Compilation proceeds through the following stages.

1. **Lexing and layout**, producing tokens with indent and dedent markers.
2. **Parsing**, by recursive descent, with recovery at line boundaries so that several errors are reported in one run.
3. **Name resolution**, which builds scopes, decides the meaning of each juxtaposition, and checks mutability and arities.
4. **Type inference**, by unification with an occurs check, followed by defaulting to `i64` and the literal fit check.
5. **Lowering** to an intermediate representation of basic blocks over virtual registers. Each operation carries its type, and loops are constructed from ordinary blocks.
6. **Code generation** of x86-64 assembly in Intel syntax, with one stack slot per virtual register. Values are kept normalised, so that narrow types wrap correctly.
7. **Assembly and linking** by the system's `as` and `ld`.

### 13.3 Wide integers

A value of 65 to 128 bits occupies two 64-bit words. Addition and subtraction use carry chains, multiplication is composed of partial products, comparison uses a borrow chain, and division and printing use a shift-and-subtract routine of 128 iterations.

### 13.4 Runtime

The runtime is supplied as assembly within the generated program and invokes the Linux kernel directly. It comprises the printing routines, a bump allocator over `mmap` in chunks of at least one megabyte, bounds and length checks, and the input and output routines. Memory is never reclaimed.

### 13.5 Diagnostics

Each error reports the file, line and column, the offending source line, and a caret beneath the faulty token. Run-time failures write one of the following to standard error and exit with status 1: `rill: no pattern matched`, `rill: index out of range`, `rill: lists have different lengths`, `rill: negative count`, `rill: division by zero`, `rill: out of memory`.

## 14. Limitations

The following constructs are recognised by the parser but do not yet compile, or are absent altogether.

- Trains of verbs such as `+/ % #`, and the verbs `**`, `^` and `!`, together with adverbs other than `/` and `~`.
- Conversion between integer widths, conversion of strings to numbers, and string concatenation.
- Functions as values, lists of lists, lists of strings, and streams as parameters, results or list elements.
- Zipping of streams, and ranges that are wide or stepped.
- Exhaustiveness checking of patterns.
- Reclamation of memory.
- Floating-point numbers and any module system.

The compiler presently depends on `as` and `ld` from binutils; a native encoder and executable-file writer remain future work.
