# blood-check

Finds writes that Blood accepts and then silently drops because they go to a copy.
`blood check` accepts them, and `blood lint` has no rule for them.

```sh
cd tools/blood-check
blood --version                # 0.0.26
blood test
blood build --release -o blood-check
./blood-check ../..            # every .blood file, the samples included
./blood-check --strict FILE    # also `mut` before a call result
```

Exit status: 0 nothing found, 1 findings, 2 usage or read error. `// blood-check: ok` on a line
silences it.

## Rules

| Rule | Shape | Upstream issue (anomalyco/blood) |
|---|---|---|
| `join-copy` | `let x = ` any of `if`, `match`, `loop`, `try`, a block or `(...)` around one, `a ?? b`, `v.get(i) ?? a` or `o?`, then a write to `x` or to a `let y = x` after it | #2791, closed |
| `let-copy` | `let p = v[i]` or `let p = a.b`, then a write to `p` | #649, open |
| `mut-temp` | `f(mut a.clone())`, `f(mut make())` (`--strict` only) | by design |

On 0.0.26 a `join-copy` write is lost when:

- a branch of `if`, `match`, `loop`, `try` or a block is an element, such as `v[i]`;
- `??` falls back to a parameter, or one branch is a parameter and another a new value;
- the write goes through the second name `y`.

`let x = o?` made such a copy up to 0.0.23. 0.0.26 refuses it (`view_escapes`) unless `o` is a
local that is not used again, and then nothing is lost. The rule still reports it.

A write is an assignment through the name, passing it as `mut`, or calling a method that changes
its receiver: the `Vec` ones, and any `fn T.name(mut ...)` in the files checked.

## Limits

The rules work on tokens and know no types, so treat a finding as a place to look.

Writes it misses:

- A destructuring such as `let (a, b) = (v[0], n)` is not followed.
- `let x = v.get(i) ?? []` copies an element that exists, and a write to `x` is not reported.
- A user method counts only when every declaration of its name in the files checked takes a
  `mut` receiver, and only when the call is a statement of its own. `let n = c.pop_front()` on a
  copy is missed, and so is any method declared in a file that was not passed in.
- A copy is not reported once its bare name is used again (stored back, passed on, returned),
  even if that use comes too late or on one branch only.
- A binding annotated with a number type, or a join with a number literal in a branch, is taken
  to be a number.
- Macros and `quote` blocks are read as ordinary code.

Findings that may be fine:

- A join of local names that own their values, written through `x`: 0.0.26 moves them, so
  nothing is lost, and reading one afterwards does not compile.
- A copy of a plain `Copy` struct is reported like a copy of an owning one. A write to it is still
  lost, though you may have meant that (a cursor you advance, a state you consume).
- A value bound out of a pattern, as in `Result.Ok { value } => value`, is taken to be a place
  even when the matched value was a temporary.

## Samples

- `samples/positive.blood` compiles on 0.0.26 and prints only zeros: every marked write is
  lost. The checker reports one finding per marked line.
- `samples/negative.blood` holds near misses, which must produce no finding.
