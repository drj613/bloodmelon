# blood-check

Finds writes that Blood accepts and then silently drops, because they go to a copy.
`blood check` and `blood lint` say nothing about them. Tested with 0.0.21 and 0.0.22; the
0.0.21 compiler still accepts every rule below except `is-bind`.

```sh
cd tools/blood-check
blood --version                # 0.0.22
blood test
blood build --release -o blood-check
./blood-check ../..            # exit 1 when something is found
./blood-check --strict FILE    # also `mut` before a call result
```

| Rule | Shape | Upstream issue (anomalyco/blood) |
|---|---|---|
| `mut-join` | `f(mut if c { a } else { b })`, also `match`, `??`, `o?`, `loop`, `try`, `((...))`, `f(mut get() ?? a)`, and `o?.push(x)` | #1982, open |
| `join-copy` | `let x = ` any of `if`, `match`, `loop`, `try`, a block or `(...)` around one, `a ?? b`, `v.get(i) ?? a` or `o?`, then a write to `x` or to a `let y = x` after it | #2791, open |
| `let-copy` | `let p = v[i]` or `let p = a.b` then a write to `p` | #649, open |
| `is-bind` | `if h.o is .Some(v) { v.n += 1 }` | #940, refused from 0.0.21 on |
| `mut-temp` | `f(mut a.clone())`, `f(mut make())` (`--strict` only) | by design |

A write is an assignment through the name, passing it as `mut`, or calling a method that
changes its receiver: the `Vec` ones, and any `fn T.name(mut ...)` found in the files
checked.

Silence a line with `// blood-check: ok`.

### Slices

`f(mut if c { a } else { b })` where `a` and `b` are slices is reported too. Element writes
reach `a` or `b`, but if `f` points its `mut [u8]` parameter at another slice, the caller
never sees it. A maintainer has said the planned fix for #1982 keeps slice-typed joins
accepted, so this check stays useful after it lands.

## Limits

The rules work on tokens and know no types, so treat a finding as a place to look.

Writes it misses:

- Destructuring, `let (a, b) = (if c { x } else { y }, n)`, is not followed.
- A user method counts only when its name is declared with a `mut` receiver everywhere it
  is declared in the files checked, and only when the call is a statement of its own.
  `let n = c.pop_front()` on a copy is missed, as is any method declared in a file that was
  not passed in.
- A copy is not reported once its bare name is used again (stored back, passed on,
  returned), even if that use comes too late or on one branch only.
- A binding whose type is annotated with a number type, or a join with a number literal in a
  branch, is taken to be a number.
- Macros and `quote` blocks are read as ordinary code.

Findings that may be fine:

- A copy of a plain `Copy` struct is reported like a copy of an owning one. Writing it is
  still lost, though you may have meant it (a cursor you advance, a state you consume).
- A value bound out of a pattern, as in `Result.Ok { value } => value`, is taken to be a
  place even when the matched value was itself a temporary.

Left to the compiler: slices (`let s = a[0..2]`), where it refuses the write, and `is`
bindings of a local from the same block that nothing reads afterwards, which it moves into
the binding.

## What it finds in the toolchain sources

On 0.0.21: `std/` 1, `compiler/` 22, `pkg/` 21. Not every one was reviewed.

## Samples

- `samples/positive.blood` compiles on 0.0.20 and 0.0.21 and prints only zeros, then `4 0`:
  every marked write is lost. The checker reports one finding per marked line.
- `samples/positive_0_0_20.blood` holds the form that 0.0.21 refuses to compile.
- `samples/negative.blood` has the near misses, which must stay quiet.

`samples/` has its own manifest, so the checker's package does not compile them.
