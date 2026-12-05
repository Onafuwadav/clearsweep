# Task order

A task can start once everything in its "Needs" line is merged into `main`.

| Task | Needs | Runs on |
| --- | --- | --- |
| 03 neighbour check | m02 | host |
| 05 research notes | nothing | host (web) |
| 06 focus library, measurement 1 | nothing | host |
| 07 config files and stamped results | nothing | host |
| 08 QNX image and scripts | m07; QNX SDP 8.0 installed | QNX guest |
| 09 priority micro-benchmark | m07, m08 | QNX guest |
| 10 header and `staged` | m04, m05, m07, m08, m09 | QNX guest |
| 11 frame store and `camd` | m02, m10 | QNX guest |
| 12 `focusd` | m05, m06, m11, m19 (and the loop metric recorded) | QNX guest |
| 13 `scand`, `superd`, faults | m03, m12 | QNX guest |
| 14 `inspectd`, run matrix | m09, m13 | QNX guest |
| 15 measurement 1 follow-ups (from the m06 review) | m06 | host |
| 16 focus metric set (OpenFlexure's Laplacian; Vollath F4 removed) | m15 | host |
| 17 analysis: README tables, plots, claim rules | nothing | host |
| 18 citation record | nothing | host (web) |
| 19 measurement 6 offline half: picks the loop metric, checks guard and fit, writes reference focus | m16 (real result also needs David's by-eye picks); must finish before 12 | host |

Not written yet: the README, the codelab, `httpd` and the dashboard, secpol, measurement 6's QNX
half, and measurement 7.

Host tasks (15 to 19) can run alongside the QNX chain (09 to 14), one at a time, because they
never use the guest.

Tasks that run at the same time must not both use the QNX guest; the guest scripts make the
second one wait.
