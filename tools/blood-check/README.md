# blood-check

Finds writes that Blood accepts and then silently drops because they go to a copy.
`blood check` and `blood lint` do not report them.

```sh
cd tools/blood-check
blood --version                # 0.0.22
BLOOD_QUERY_V2_COLD=1 blood test
BLOOD_QUERY_V2_COLD=1 blood build --release -o blood-check
./blood-check ../..            # every .blood file, the samples included
./blood-check --strict FILE    # also `mut` before a call result
```

Exit status: 0 nothing found, 1 findings, 2 usage or read error. `// blood-check: ok` on a line
silences it.

## Rules

| Rule | Shape | Upstream issue (anomalyco/blood) |
|---|---|---|
| `mut-join` | `f(mut if c { a } else { b })`, also `match`, `??`, `o?`, `loop`, `try`, `((...))`, `f(mut get() ?? a)`, and `o?.push(x)` | #1982, open |
| `join-copy` | `let x = ` any of `if`, `match`, `loop`, `try`, a block or `(...)` around one, `a ?? b`, `v.get(i) ?? a` or `o?`, then a write to `x` or to a `let y = x` after it | #2791, open |
| `let-copy` | `let p = v[i]` or `let p = a.b`, then a write to `p` | #649, open |
| `is-bind` | `if h.o is .Some(v) { v.n += 1 }` | #940, refused from 0.0.21 on |
| `mut-temp` | `f(mut a.clone())`, `f(mut make())` (`--strict` only) | by design |

The 0.0.21 compiler accepts every shape above except `is-bind`.

A write is an assignment through the name, passing it as `mut`, or calling a method that changes
its receiver: the `Vec` ones, and any `fn T.name(mut ...)` in the files checked.

With slices, `f(mut if c { a } else { b })` element writes reach `a` or `b`, but if `f` points its
`mut [u8]` parameter at another slice, the caller never sees it.

## Limits

The rules work on tokens and know no types, so treat a finding as a place to look.

Writes it misses:

- A destructuring such as `let (a, b) = (if c { x } else { y }, n)` is not followed.
- A user method counts only when every declaration of its name in the files checked takes a
  `mut` receiver, and only when the call is a statement of its own. `let n = c.pop_front()` on a
  copy is missed, and so is any method declared in a file that was not passed in.
- A copy is not reported once its bare name is used again (stored back, passed on, returned),
  even if that use comes too late or on one branch only.
- A binding annotated with a number type, or a join with a number literal in a branch, is taken
  to be a number.
- Macros and `quote` blocks are read as ordinary code.

Findings that may be fine:

- A copy of a plain `Copy` struct is reported like a copy of an owning one. A write to it is still
  lost, though you may have meant that (a cursor you advance, a state you consume).
- A value bound out of a pattern, as in `Result.Ok { value } => value`, is taken to be a place
  even when the matched value was a temporary.

## Samples

- `samples/positive.blood` compiles on 0.0.20 and 0.0.21 and prints only zeros, then `4 0`: every
  marked write is lost. The checker reports one finding per marked line.
- `samples/positive_0_0_20.blood` holds the form that 0.0.21 refuses to compile.
- `samples/negative.blood` holds near misses, which must produce no finding.
