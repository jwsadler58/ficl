# Ficl 3.071 Release Notes

**Release Date:** 15 Dec 2026

A small update to 3.07 that adds user breakpoints to the debugger.

## Debugger
* New `B` command toggles a breakpoint at the current instruction; `C` clears
  all breakpoints. `G` now runs to the next breakpoint
* Instructions with a breakpoint are marked with `*` in listings
* The step prompt shows the next instruction with its decoded operand
  (e.g. `next: lit 7`, `next: branch0 ->+5`)
* The debug session ends automatically when the debugged word returns, on `Q`,
  or when an error resets the VM; all breakpoints are discarded
* `FORGET` and `MARKER` clear breakpoints in the code they remove

## Upgrading
* C code only: `FICL_SYSTEM.bpStep` is replaced by the breakpoint table
  `bpTable` (slot 0 is the step breakpoint)

---

# Ficl 3.07 Release Notes

**Release Date:** 11 Dec 2026

Ficl now compiles colon definitions to a compact bytecode format. Each compiled
cell holds an 8-bit opcode plus a signed immediate operand, so branches, small
literals, and references to colon definitions, variables, and constants take a
single cell. SEE and the debugger have been rewritten for the new format.
This release also adds a benchmark suite, new build options, and portability fixes.

---

## Bytecode Compilation
* Colon definitions compile to a stream of bytecode cells: opcode in the low
  8 bits, sign-extended immediate in the remaining bits (`BC_OP`, `BC_IMM`,
  `BC_MAKE` in ficl.h)
* Branch, loop, and `OF` offsets are carried in the immediate field
* Small literals compile to one cell (`LIT`); full-width literals use `WIDLIT`
* Colon definitions, `VARIABLE`, `CREATE`, `VALUE`, and `USER` words compile
  to a single cell holding a dictionary-relative offset or user-area index
* `CONSTANT`, `2CONSTANT`, and `FCONSTANT` are inlined as literals
* New opcodes: `ADDRLIT`, `WIDLIT`, `DOES_CALL`, `FLIT`, `VALUE`, `STEP_BREAK`
* New dictionary functions `dictCompileLit` and `dictCompileWordRef`
* `COMPILE,` now uses `(compile,)` to emit bytecode instead of `,`

## Tools
* `SEE` is a table-driven disassembler for the new bytecode format
* The debugger sets breakpoints by writing a `STEP_BREAK` opcode and restoring
  the original cell when the breakpoint fires or is cleared

## Bug Fixes
* Fixed compiled references to `VALUE` words (regression test added)
* Removed strict-aliasing violations in dpmath.h and dict.c (type punning now uses `memcpy`)
* Linux builds detect `__linux__` as well as `linux`

## Build Options
* New `FICL_WANT_RANDOM` makes `random` and `seed-random` optional (off in ficlmin)
* stdio and float headers are included only when `FICL_WANT_FILE` /
  `FICL_WANT_FLOAT` are enabled
* `FICL_UNREACHABLE()` lets GCC and Clang drop the bounds check on the inner
  loop's opcode switch
* makefile.linux: new `all`, `ficl32test`, and `docker32` targets test 64-bit
  floats on a 32-bit host in a linux/386 Docker container

## Benchmarks
* New test/bench.fr, adapted from https://www.theultimatebenchmark.org/
  (countup, arithm, nesting, logic, stacks, memory)
* `./ficl --bench` runs the benchmarks and exits

## Web Demo and Docs
* Pasting multiple lines into the demo runs each line in turn
* Code examples have copy-to-clipboard buttons
* Fixed the `>buf` example

## CI
* GitHub Actions run on Node 24 with updated action versions

## Upgrading

Standard Forth source needs no changes. Forth code that compiles execution
tokens with `,` instead of `COMPILE,`, or that reads compiled definitions as
lists of xts, must be updated. C code that walks compiled definitions directly
is also affected:
* `IPTYPE` is now `CELL *` (was `FICL_WORD **`)
* `M_VM_STEP` has been removed; use `vmInnerLoop` or `vmStep`
* `FICL_SYSTEM.pInterp` is an array of bytecode `CELL`s
* `FICL_BREAKPOINT.origXT` is replaced by `origCell`

---

## Acknowledgments

Special thanks to:
- **Periklis Akritidis** for build option improvements (PR #40)

---

## Links

- Git Tag: `ficl3071`
- Previous Release: `ficl307`
