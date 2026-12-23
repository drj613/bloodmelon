# blood-check

Finds writes that Blood accepts and then silently drops, because they go to a copy.
`blood check` and `blood lint` say nothing about them. Built and tested with 0.0.21; the
0.0.21 compiler still accepts every rule below except `is-bind`.

```sh
cd tools/blood-check
blood --version                # 0.0.21
blood test
blood build --release -o blood-check
./blood-check ../..            # exit 1 when something is found
./blood-check --strict FILE    # also `mut` before a call result
```

| Rule | Shape | Upstream issue (anomalyco/blood) |
|---|---|---|
| `mut-join` | `f(mut if c { a } else { b })`, also `match`, `??`, `o?`, `loop`, `try`, and `o?.push(x)` | #1982, open |
| `join-copy` | `let x = if c { a } else { b }` then a write to `x` | #2791, open |
| `let-copy` | `let p = v[i]` or `let p = a.b` then a write to `p` | #649, open |
| `is-bind` | `if h.o is .Some(v) { v.n += 1 }` | #940, refused from 0.0.21 on |
| `mut-temp` | `f(mut a.clone())`, `f(mut make())` (`--strict` only) | by design |

Silence a line with `// blood-check: ok`.

### Slices

`f(mut if c { a } else { b })` where `a` and `b` are slices is reported too. Element writes
reach `a` or `b`, but if `f` points its `mut [u8]` parameter at another slice, the caller
never sees it. A maintainer has said the planned fix for #1982 keeps slice-typed joins
accepted, so this check stays useful after it lands.

## Limits

The rules work on tokens and know no types, so treat a finding as a place to look.

- A copy of a plain `Copy` struct is reported like a copy of an owning one. Writing it is
  still lost, though you may have meant it.
- A copy is not reported once its bare name is used again (stored back, passed on,
  returned), even if that use comes too late or on one branch only.
- A binding whose type is annotated with a number type, or a join with a number literal in a
  branch, is taken to be a number.
- Destructuring `let (a, b) = ...` is not followed.
- Slices (`let s = a[0..2]`) are left to the compiler, which refuses the write.
- `is` bindings are not reported when the tested value is a local from the same block that
  nothing reads afterwards: the compiler moves it into the binding.

## What it finds in the toolchain sources

On 0.0.21: `std/` none, `compiler/` 23, `pkg/` 22. Not every one was reviewed.

## Samples

- `samples/positive.blood` compiles on 0.0.20 and 0.0.21 and prints only zeros, then `4 0`:
  every marked write is lost. The checker reports one finding per marked line.
- `samples/positive_0_0_20.blood` holds the form that 0.0.21 refuses to compile.
- `samples/negative.blood` has the near misses, which must stay quiet.

`samples/` has its own manifest, so the checker's package does not compile them.
