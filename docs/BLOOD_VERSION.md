# Blood version log

Every benchmark and check result names the Blood release it was made with.

Up to 0.0.22 every build needed `BLOOD_QUERY_V2_COLD=1`, because a rebuild could link old code
(#2519). 0.0.23 fixes that. Fifteen edits of `core/nds` were built one after another in two
folders that share a cache. The five built with `--lto thin` gave the binary of a cold build.
Without `--lto thin` a cold build lays the code out differently; five of those ten were built
again with an empty cache and gave the binary the shared cache gave. Compare instruction counts
only between builds of the same kind.

| Date | Version | Compiler commit | Checks rerun |
|---|---|---|---|
| 2026-12-23 | 0.0.20 | aca318dd3399d2e5fd63f1c4ac201eb34419c615 | First use |
| 2026-12-24 | 0.0.21 | 37743b769c9addf5c6ed0357caede6d6e8979992 | Every example and reproduction, against 0.0.20: four reproductions fixed, one API change (`Box` slot access) |
| 2026-12-24 | 0.0.22 | 0d07ddcf89721ce27cff19f8a346029fc0f28937 | Every example and reproduction, against 0.0.21: same results, one clearer error message. Judge 52 of 52, `blood-check` 13 of 13, dispatch counts unchanged (22.92 and 18.99 for `match`, 27.67 for a table with `--lto thin`) |
| 2026-12-25 | 0.0.23 | f3fc22cb0beab5bef698feaf274a7d472deb61af | Every example and reproduction, against 0.0.22: #2519, #1982 and #2157 fixed, the rest the same. The core gate, the vectors and planted errors of `render2d`, `render3d` and `geometry`, judge 52 of 52, `blood-check` 13 of 13. x86 instructions per guest instruction in `core/nds` 0.1 % lower; `render2d` 1 to 9 % lower a frame, `render3d` 1.4 % higher |
| 2026-12-29 | 0.0.26 | 5e39bf1df33b6f948a10ad29dc8060682bf0233d | Every example and reproduction, against 0.0.23: #645 fixed, `let c = o?` no longer makes a silent copy (part of #2791), clearer messages for #1946 and #2446, the rest the same. New fault: `--symbols` crashes Clang 22 on programs with `fn` values (#10545, fixed upstream after the release). The core gate, 123 saved states for 660 frames in both modes against the reference, the vectors and planted errors of every unit, judge 52 of 52, `blood-check` 14 of 14. No result differs. x86 instructions per guest instruction in `core/nds` 0.2 to 0.45 % lower over 16 cases. `render2d` within 0.4 % a frame, `render3d` 1.7 % lower, `geometry` 0.2 % lower. Memory of a session unchanged within 0.1 % |
