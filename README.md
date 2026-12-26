# Rill

Rill is a small compiled language for Linux x86-64. It is dense and symbolic, evaluates right to left with no operator precedence, and has integers of any width from 1 to 128 bits. Programs compile to static executables that need no libc.

```
>>! +/ 10 # *~ [1,3..]
```

That line squares the odd numbers, takes the first ten and sums them. The pipeline is fused into a single loop, so no list is built. It prints `1330`.

## Features

- Right-to-left evaluation
- `i1` to `i128` and `u1` to `u128`, including `i67` and `u67`. six seveeen
- Lists with elementwise operations, folds and ranges
- Lazy infinite streams
- Pattern-matching functions, with no `if` or `while`
- Seven keywords: `orbit`, `fixpoint`, `quiesce`, `alloc`, `store`, `load`, `invoke`
- Strings, stdin and file I/O


### Build

From the repository root:

```sh
cmake -S . -B build
cmake --build build
```

### Compile and run an example

```sh
./build/rill test.rill -o test
./test
```

Try the other examples:

```sh
./build/rill examples/fact.rill -o fact && ./fact
./build/rill examples/fib.rill -o fib && ./fib
./build/rill examples/sum.rill -o sum && ./sum
```
## Example programs

### Hello

```rill
>>! "hello"
```

### Recursive function with pattern clauses

```rill
fact : u67 => u67
fact :: 0 => 1
     :: n => n * fact (n - 1)

>>! fact 20
```

### Stream and fold

```rill
orbit fib <~ 0 1 => (a b) => b (a+b)
>>! +/10#fib
```

See [`examples/`](examples/) for complete small programs.

See `docs/` for the language reference and design notes.

