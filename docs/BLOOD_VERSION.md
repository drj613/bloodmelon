# Blood version log

Every benchmark and check result names the Blood release it was made with.

| Date | Version | Compiler commit | Stage | Checks rerun |
|---|---|---|---|---|
| 2026-12-23 | 0.0.20 | aca318dd3399d2e5fd63f1c4ac201eb34419c615 | measurement and prototypes | first use |
| 2026-12-24 | 0.0.21 | 37743b769c9addf5c6ed0357caede6d6e8979992 | measurement and prototypes | adopted before any port code; every example and reproduction rerun, compared with 0.0.20: four reproductions fixed, one intentional API change (`Box` slot access). Checks build with `BLOOD_QUERY_V2_COLD=1` because of #2519 |
