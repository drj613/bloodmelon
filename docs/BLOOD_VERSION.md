# Blood version log

Every benchmark and check result names the Blood release it was made with. Builds and checks set
`BLOOD_QUERY_V2_COLD=1` because of Blood issue #2519. Issues #2519 and #1982 are open in 0.0.22.

| Date | Version | Compiler commit | Checks rerun |
|---|---|---|---|
| 2026-12-23 | 0.0.20 | aca318dd3399d2e5fd63f1c4ac201eb34419c615 | First use |
| 2026-12-24 | 0.0.21 | 37743b769c9addf5c6ed0357caede6d6e8979992 | Every example and reproduction, against 0.0.20: four reproductions fixed, one API change (`Box` slot access) |
| 2026-12-24 | 0.0.22 | 0d07ddcf89721ce27cff19f8a346029fc0f28937 | Every example and reproduction, against 0.0.21: same results, one clearer error message. Judge 52 of 52, `blood-check` 13 of 13, dispatch counts unchanged (22.92 and 18.99 for `match`, 27.67 for a table with `--lto thin`) |
