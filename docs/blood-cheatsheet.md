# Blood cheat sheet for emulator code

Blood 0.0.21 on Linux x86-64, rerun with the same results on 0.0.22. Every claim comes from a program in
[blood-examples/](blood-examples/) that was compiled and run, or is marked "read only"
(taken from `blood guide` or the standard library source, not run).

Where 0.0.20 differs, the line says so.

## Read this first: ways to get a wrong result

The compiler accepts all of these and says nothing.

| Trap | What happens | Do this |
|---|---|---|
| `f(mut if c { a } else { b })`, also `match`, `??`, `o?`, `loop`, `try`, `o?.push(x)` | `f` changes a copy. Upstream #1982 | Name the place in each branch |
| `let x = if c { a } else { b }` then write `x` | `x` is a copy, although `let x = a` would move. #2791 | Write through `a` or `b` |
| `let p = v[i]` or `let p = s.field`, then write `p` | `p` is a deep copy. #649 | `v[i].n = 1`, or pass `mut v[i]` |
| `x += f(mut x)` | What `f` wrote to `x` is lost. #1215 | Call first, then add |
| `f(v, g(mut v))` | `f` sees `v` after `g` changed it. #917 | Bind `g`'s result first |
| A local `Vec` or `Bytes` whose pointer C or generated code keeps | It is freed after its last Blood use, not at scope end. #717 | Keep it in a longer-lived struct, or use `mmap` |
| Rebuild after moving two calls around | The old code can be linked. #2519. Deleting `.blood` does not help, and the stale code can come from a build in another folder | `BLOOD_QUERY_V2_COLD=1 blood build ...` |

`tools/blood-check` finds the first three. Run it on your code before you trust a test
failure that looks impossible.

## Versions and commands

```sh
blood --version                        # blood 0.0.21
blood run prog.blood                   # one file
blood build --release -o prog          # a package
blood test                             # builds with --dev unless --release is given
blood bench
blood guide <topic>                    # language, ownership, bytes, ffi, perf, traps, ...
```

`--release` keeps overflow, shift, division and bounds checks. They end the process with
exit status 101 and a `blood trap:` line (`01b_traps.blood`).

## Package layout

A directory with `package.blood`, and `.blood` files that start with `namespace <name>`.
The entry is `"<name>.main"`.

```blood
Package {
    name: "jit"
    entry: "jit.main"
    ffi: Ffi { symbols: ["mmap", "munmap", "jit_*", "@indirect"] }
}
```

Several packages go under a `workspace.blood` with `Workspace { members: ["app", "lib"] }`.
A dependency is `deps: [Dep { name: "lib", source: .Path { path: "../lib" } }]`. Tests go
in `*_tests.blood` files.

## Integers

`01_ints.blood`, `02_bits_flags.blood`.

- `u8` to `u64` and `i8` to `i64`. There is no implicit conversion.
- `x.to_u8()`, `to_i32()` and the rest truncate. They never trap. A negative `i64` turned
  into `u64` wraps silently (#594).
- Sign-extend through the signed type: `b.to_i8().to_i32().to_u32()`.
- `+ - *` trap on overflow, `<<` and `>>` trap when the count is at least the width, and
  `/ 0` traps.
- Wrapping: `a.wrapping_add(b)`, `wrapping_sub`, `wrapping_mul`, or `@overflow(wrap)` on
  the whole function. Under `@overflow(wrap)` shift counts are masked, so `1u32 << 33` is
  `2`. ARM's rules for counts of 32 and more need their own branch.
- There is no `wrapping_shl`. Use a small `@overflow(wrap)` function.
- `>>` on a signed type is arithmetic.
- An untyped literal shifted by a narrow count takes the count's type, so `(1 << p) > x`
  can trap (#1672). Write `1u64 << p`.

### Rotates, bit fields, carry, overflow, long multiply

```blood
x.rotate_right(n)   x.rotate_left(n)   x.leading_zeros()   x.trailing_zeros()
x.popcount()        x.swap_bytes()     x.reverse_bits()
let rn: u32 = (insn >> 16u32) & 0xFu32

// ADC with NZCV. SBC and SUB are adc(a, ~b, carry), so C means "no borrow".
let (r, c) = std.u32.carrying_add(a, b, carry)
let v: bool = ((~(a ^ b)) & (a ^ r)) >> 31u32 != 0u32

let u: u64 = a.to_u64() * b.to_u64()                       // UMULL
let s: i64 = a.to_i32().to_i64() * b.to_i32().to_i64()     // SMULL
let w: std.u64.Wide = std.u64.mul_wide(x, y)               // w.hi, w.lo
let h: u64 = x.mul_hi(y)
```

Rotate counts wrap at the width: `ror` by 32 is the value itself.

## Bytes in memory

`05_bytes.blood`.

```blood
std.bytes.load_u32_le(m.ram, at)                  // also u16, u64, i16
std.bytes.store_u32_le_slice(mut m.ram, at, v)    // also u16, u64
m.ram[at].to_i8().to_i32().to_u32()               // LDRSB
std.slice.copy_bytes(mut dst[0..n], src[a..a + n])
```

The same calls take a `Vec<u8>` or an inline array. Unaligned offsets are fine. An
unaligned guest access still needs its own rule, such as `addr & 0x3F_FFFC`.

## State layout

`03_structs.blood`, `04_heap_state.blood`, `split/`.

- Structs hold fixed arrays inline (`r: [u32; 16]`, `ram: [u8; 4194304]`).
- `mut n.arm9, mut n.bus` passes two parts of one struct to a function at once. It passes
  addresses: the callee saw the same address before and after a million calls, and the
  allocation and buffer-copy counters did not move (`split/`). No two `mut` arguments may
  overlap.
- `Box.new(value)` builds `value` on the stack first. With the default 8 MiB stack, a
  4 MiB array inside a larger struct crashed a `--dev` build and ran in `--release`. An
  8 MiB array crashes `--dev` and `blood test`. When one stack frame would pass 16 MiB the
  compiler refuses with `stack frame size ... exceeds limit`; an 8 MiB array in a nested
  struct returned from a function is already enough. `ulimit -s unlimited` helps the dev
  build. A `Vec<u8>` for the big regions avoids all of it.
- Since 0.0.21 the handle inside `Box` is private. Write through a one-element slice:

```blood
let s: [Nds] = b.view_of_mut()     // does not exist on 0.0.20
run(mut s[0], 1000u64)
```

- `let p = v[i]` copies. See the table at the top.
- `b.view()` reads through a `Box`. `std.mem.size_of<T>()` gives the size.
- A struct with a `fn` pointer field counts as holding a view, which makes some correct
  code fail to compile (#2157).

## Bounds and overflow checks

Instructions per iteration of one load and one store at a scattered address
(`interp/`, default `--release`):

| Form | Instructions | Checks left |
|---|---:|---|
| `Vec<u8>` field, checked `+` | 25 | bounds, overflow |
| `Vec<u8>` field, `@overflow(wrap)` | 21 | bounds |
| `Vec<u8>` field, masked index | 21 | bounds |
| `Vec<u8>` field with `requires h.ram.len() == 65536` | 20 | bounds. The store's copy-on-write test reloads the length |
| raw `MutPtr<u8>` | 16 | a null check per access (#1309) |
| inline `[u8; 65536]`, masked index | 7.25 | none, and the loop is unrolled |
| `mut [u8]` parameter, `requires ram.len() == 65536`, masked index | 7.25 | none |

The last row is the one to use. Keep memory in a `Vec<u8>` or an array, and give hot
functions a slice with the length stated:

```blood
fn run(mut ram: [u8], steps: u64) requires ram.len() == 65536u64 {
    ...
    let at: u64 = a & 0xFFF8u64        // provably below 65536
    ram[at] = ...
}
run(mut heap.ram.view_of_mut(), n)
```

There is no unchecked indexing in the standard library. To see what survived, use
`blood profile ENTRY --static` or `--fn NAME --asm` (read only), or
`blood build --release --symbols` then `objdump -d`.

## Dispatch

Instructions per guest instruction in a 16-operation interpreter, 8 million steps
(`interp/`):

| Form | Default release | `--lto thin` |
|---|---:|---:|
| `match` with the bodies inline | 22.9 | 19.0 |
| `match` calling small functions, no annotation | 22.9 | 19.0 |
| `match` calling `@inline(never)` functions | 25.7 | 21.7 |
| table of `fn` values | 57.7 | 27.7 |
| table of `CFn` addresses called with `@indirect` | 63.7 | 42.7 |

Use a `match`. It compiles to a bounds check and one jump through a table. A table of `fn`
values copies each 16-byte entry around and calls an empty drop function several times.
`--lto thin` removes those calls.

Tail calls: a handler that ends in `next(...)` was turned into a jump in `--release`
(30.7 instructions against 24.6 for a plain loop over the same 4 operations). Nothing
guarantees it, and the `--dev` build of the same program overflows its stack. Don't
depend on it.

Refused syntax: `table[i](x)` (#969, bind `let f = table[i]` first), and a `const` array
of functions (#2446, build the table at run time). `06_fnptr.blood`.

## Inlining

- `@inline` is a hint. `@inline(never)` is obeyed. `@inline(always)` is sometimes ignored
  (#2423, read only). `@cold` marks slow paths (read only).
- A release build of a large program is split into objects, and calls between them are not
  inlined (#3423, read only). `--lto thin` fixes it, and in the table above it saves 4
  instructions per dispatch even in a tiny program.

## Threads and atomics

`07_threads.blood`, `osmap/`.

```blood
provide { std.tasks.PoolTasks } {
    scope {
        let a = fork { work(hits) }
        a.join_ok()
    }
}
let hits: std.sync.Atomic<u64> = std.sync.Atomic.new(0u64)
let _ = hits.fetch_add(1u64, std.sync.Ordering.Relaxed)
ready.store(1u32, std.sync.Ordering.Release)
ready.load(std.sync.Ordering.Acquire)
```

`PoolTasks` runs forks on OS threads. `BLOOD_THREADS` sets the width (read only).
`blood check` can accept a `fork` that `blood build` refuses (#2658), so build before
believing it. `.load()` on a `view Atomic<T>` parameter or on an element of a slice that a
call returns fails to compile (#1946, #3002, read only).

## FFI

`ffimap/`, `osmap/`, `jit/`.

```blood
shareable extern service Sys {                 // `shareable` so forks can use it
    fn mmap(addr: u64, len: u64, prot: i32, flags: i32, fd: i32, off: i64) -> i64 = "mmap";
    fn sigaction(sig: i32, @ptr act: [u64], @ptr mut old: [u64]) -> i32 = "sigaction";
}
provide { std.Unsafe } {
    provide { Sys } { ... }
}
```

- Every C symbol is listed in `ffi.symbols` in `package.blood`. Wildcards work (`jit_*`).
- `std.ffi.MutPtr.from_raw<u32>(addr)` then `.read()`, `.write(v)`, `.read_at(i)`,
  `.write_at(i, v)`, `.add(i)`. These need `std.Unsafe`.
- `@repr(C)` structs passed as `mut s: S` arrive as `S*`. `@ptr [T]` arrives as `T*`.
- `std.sys.Fs` has read-only mappings (`mmap_ro_os`, `mmap_ro_fd`, read only). For
  anything writable, declare `mmap` yourself.
- Two mappings of one `memfd` page give mirrored memory (`ffimap/`).

## Generated code (JIT)

`jit/` runs in both `--release` and `--dev`.

1. `mmap` a writable page, write the bytes, `mprotect` it to read and execute.
2. Call it: declare `@indirect fn run(fp: u64, mut cpu: Cpu) -> u32;` in an extern
   service, and put `"@indirect"` in `ffi.symbols`.
3. Call back into Blood: write the callee as `@c_fn("jit_helper") fn helper(mut cpu: Cpu,
   x: u32) -> u32`, get its address with `@c_symbol("jit_helper") fn helper() ->
   std.ffi.CFn<u64>;` and `std.ffi.CFn.raw(...)`.
4. A trap inside a callback ends the process with status 101 and the usual message. It
   does not unwind through your generated frames.
5. A `SIGSEGV` handler can repair a page and resume, which is what fastmem needs. Declare
   it `@c_fn("name", signal_safe: true)`.

Rules that cost me time: a `@c_fn` may not need a service that has an `@indirect`
function, so keep those in a service of their own. A signal-safe callback cannot open a
`provide`, so it cannot get `std.Unsafe`. Use `memcpy` through FFI there. Calling into a
`@c_fn` through `@indirect` cost 38 instructions more than a direct call, 21 with
`--lto thin` (`interp/`, `cfn` against `call`).

## OS access

- **Sockets**, `09_sockets.blood`. `std.sys.Unix.listen/connect/accept`,
  `std.sys.Net.listen/connect/accept/send/recv`. `std.os.Fd` is linear: `defer
  std.sys.Net.close_quiet(move fd)` right after opening it.
- **Subprocesses**, `10_process_signals.blood`. `std.sys.command("sh")`, `std.sys.arg`,
  `std.sys.Process.run_status(c)` returns status, stdout and stderr. A timeout
  (`c.timeout_ns`) is an error of kind `TimedOut`, not a result.
- **Signals**: `std.sys.Signals.open([std.sys.Signal.Usr1])` and `wait`, under
  `provide { std.sys.Signals.Live }`.

## Libraries

`08_compress_hash_json.blood`, `11_png_main.blood`, `cli/`.

```blood
std.compress.gzip.compress(data)       std.compress.gzip.decompress(gz, max_out)?
std.compress.deflate.deflate_zlib(data)  std.compress.deflate.inflate_zlib(zl, options)?
std.compress.zstd.compress(data)       std.compress.zstd.decompress(zs, max_out)?
std.hash.crc32(data)   std.hash.fnv1a(data)   std.hash.wyhash(data, seed)   std.hash.Blake3

@derive(std.Json) struct Rec { ... }
std.json.encode(r)                     std.json.decode<Rec>(text)?

@derive(cli.Command) pub struct Run { ... }
cli.parse<Run>(std.os.args())?         // cli.report(err) prints usage errors
```

PNG is not in `std`. It is in the `image` package that ships with the toolchain source
(`pkg/image`). The example's header shows the workspace it needs; a path outside the
workspace is refused.

## Tests and benchmarks

`perf/`.

```blood
test "dispatch is deterministic" { assert step_match(5u32, 0u32) == 5u32 }
test "seeded" (seed: u64) { ... }                     // runs seeds 0..7

pub fn bench_dispatch(mut b: std.perf.Bencher) -> u64 {
    let acc: u32 = 1u32
    while b.step() { ... }
    acc.to_u64()
}
```

A benchmark that needs a service is refused. For instruction counts inside a program, call
`perf_event_open` through `syscall` (`interp/count.blood`).

## Sanitizers, PGO, LTO

- `--lto thin` and `--lto full` built and ran.
- `--asan`, `--tsan`, `--ubsan` exist. They need Clang's compiler-rt libraries, which this
  machine lacks, so none ran (read only).
- `--pgo generate`, then `--pgo use=merged.profdata`. The generate build failed to link
  here for the same reason (#660 is a related Fedora bug). Read only.

## Compile time and memory

Generated packages with many opcode handlers, each in its own function, dispatched by one
`match` over `u32`. Cold builds, one run each, `BLOOD_JOBS=2`, on an i7-8565U that was
doing other work. Memory is the peak of the whole process tree.

| Lines | `check` | `build --release` | rebuild, one line changed | `test` |
|---:|---:|---:|---:|---:|
| 5,000 | 1.2 s, 116 MB | 3.8 s, 338 MB | 1.0 s, 166 MB | 2.9 s, 198 MB |
| 30,000 | 3.4 s, 221 MB | 14.1 s, 299 MB | 1.9 s, 189 MB | 7.5 s, 311 MB |

On the same inputs 0.0.20 took 3.6 s, 11.4 s, 2.0 s and 8.2 s at 30,000 lines.

One function is where it goes wrong:

- A `match` whose arms each have a `let` and an array access uses memory in proportion to
  the square of the arm count: 1,024 arms 240 MB, 2,048 arms 620 MB. A 4,096-arm version
  was killed at 1.5 GB. The same 4,096 arms with one function each: 300 MB, 3.5 s.
- About 254 `let` statements in one block are refused with "nesting exceeds maximum resolve
  depth" (#2438).
- A very long flat function can overflow the compiler's stack (#2668, read only).

So generate one function per opcode and keep the dispatch arms to a call.

## Other things that will bite

- A method that calls a free function of the same name could call itself (#2630). The
  upstream reproduction behaves on 0.0.21 and crashed or hung on 0.0.20.
- x86-64 release builds can get `bitmask().reverse_bits().swap_bytes()` wrong with newer
  Clang (#3249, read only: it did not reproduce with Clang 22).
- `view std.Vec<T>` or `view Bytes` no longer passes where a generic `[T]` is wanted
  (#3077). Call `.view_of()`.
- Type aliases need a `where` rule. `type Step = fn(u64) -> u64` is refused.
