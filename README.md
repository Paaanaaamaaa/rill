# Rill

Read it backwards.

Rill is a small compiled language for Linux x86-64. It is dense and symbolic, evaluates right to left with no operator precedence, and has integers of any width from 1 to 128 bits. Programs compile to static executables that need no libc.

```
>>! +/ 10 # *~ [1,3..]
```

That line squares the odd numbers, takes the first ten and sums them. The pipeline is fused into a single loop, so no list is built. It prints `1330`.

## Features

- Right-to-left evaluation, no precedence
- `i1` to `i128` and `u1` to `u128`, including `i67` and `u67`
- Lists with elementwise operations, folds and ranges
- Lazy infinite streams, fused into loops
- Pattern-matching functions, with no `if` or `while`
- Three keywords: `orbit`, `fixpoint`, `quiesce`
- Strings, stdin and file I/O

## Build

You need a C++20 compiler, CMake, and binutils (`as` and `ld`).

```
cmake -S . -B build && cmake --build build
./build/rill examples/tour.rill -o tour
./tour
```

Other modes: `rill --tokens|--ast|--sema|--types|--ir|--asm file.rill`

Run the tests with `tools/run_tests.sh`.

## Status

The compiler works for a subset of the language. Not done yet:

- Trains of verbs such as `+/ % #`, and the verbs `**`, `^`, `!`
- Conversion between widths, and string to number
- Functions as values, lists of lists
- Freeing memory
- Replacing `as` and `ld` with a native encoder

See `docs/` for the language reference and design notes.

## Credits

Designed by [your name]. Built with AI assistance for much of the compiler code.
