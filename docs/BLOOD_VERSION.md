# Blood version log

Every benchmark and check result names the Blood release it was made with.

| Date | Version | Compiler commit | Stage | Checks rerun |
|---|---|---|---|---|
| 2026-12-23 | 0.0.20 | aca318dd3399d2e5fd63f1c4ac201eb34419c615 | measurement and prototypes | first use |
| 2026-12-24 | 0.0.21 | 37743b769c9addf5c6ed0357caede6d6e8979992 | measurement and prototypes | adopted before any port code; every example and reproduction rerun, compared with 0.0.20: four reproductions fixed, one intentional API change (`Box` slot access). Checks build with `BLOOD_QUERY_V2_COLD=1` because of #2519 |
| 2026-12-24 | 0.0.22 | 0d07ddcf89721ce27cff19f8a346029fc0f28937 | prototypes | adopted before any port code; every example and reproduction rerun, compared with 0.0.21: same results, one clearer error message. Judge 52 of 52, `blood-check` 13 of 13, dispatch counts unchanged (22.92 and 18.99 `match`, 27.67 table with `--lto thin`). #1982 and #2519 are still open, so builds keep `BLOOD_QUERY_V2_COLD=1` |
