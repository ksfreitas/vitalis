## Idle resource measurement

| Item | Value |
|---|---|
| Started | 2026-12-06 11:23:43 (local time) |
| Window | 120 s, sample every 1 s, 120 samples |
| Computer | KSDESK |
| OS | Microsoft Windows 11 Pro 10.0.26300 (build 26300) |
| CPU | AMD Ryzen 7 9800X3D 8-Core Processor, 16 logical processors |
| GPU | AMD Radeon(TM) Graphics; NVIDIA GeForce RTX 4080 SUPER |
| RAM | 61.6 GiB |
| Target | Vitalis, PID 43824 |
| Explorer | explorer, PID 10500 |

| Metric | Min | Avg | P50 | P95 | Max | First | Last | Change |
|---|---|---|---|---|---|---|---|---|
| Vitalis CPU, % of one logical CPU | 0.00 | 0.30 | 0.00 | 1.57 | 3.14 | 0.00 | 0.00 | 0.00 |
| Vitalis CPU, % of whole machine | 0.000 | 0.019 | 0.000 | 0.098 | 0.197 | 0.000 | 0.000 | 0.000 |
| Vitalis private bytes, MiB | 10.1 | 10.5 | 10.5 | 10.6 | 10.6 | 10.6 | 10.5 | -0.1 |
| Vitalis working set, MiB | 28.4 | 28.7 | 28.6 | 28.7 | 28.7 | 28.6 | 28.7 | 0.1 |
| Vitalis handles | 266 | 267 | 267 | 267 | 267 | 267 | 267 | 0 |
| Vitalis threads | 4 | 5 | 4 | 7 | 7 | 7 | 4 | -3 |
| explorer CPU, % of one logical CPU | 0.00 | 0.23 | 0.00 | 1.57 | 1.57 | 0.00 | 0.00 | 0.00 |
| explorer CPU, % of whole machine | 0.000 | 0.015 | 0.000 | 0.098 | 0.098 | 0.000 | 0.000 | 0.000 |

Change is last minus first. CPU percentages come from the TotalProcessorTime delta over the wall time between samples.

## Run notes (run-vitalis-idle.ps1)

| Item | Value |
|---|---|
| Vitalis.exe | C:\Users\cassio\GitHub\vitalis\native\windows\build-mvp\Release\x64\Vitalis.exe |
| Vitalis.exe SHA-256 | 0A63C49A04325657A0EFC41D1473875A9B8A86C7DF8EDE99343AB0468FCFC41D |
| Settings | 28CF248D4F096C7F4C54DA4070B203DD344DD7BF0ACA1F74E7556C4ED7EA7CCE (C:\Users\cassio\AppData\Local\Temp\vitalis-t084-settings\B6-default6-interval5.json) |
| Warm-up before the window | 20 s |
| --exit-after | 155 s |
| Process end | exited by its --exit-after timer, code 0 |
| Data folder files at exit | capabilities.json (1804 bytes); history.vtr (539662 bytes); settings.json (5600 bytes); state.json (200 bytes); vitalis.log (979 bytes) |
| Corrupt files | none |
| Data folder | removed after the run |

vitalis.log, verbatim:

```text
2026-12-06T14:23:22.017Z [INFO] resident start
2026-12-06T14:23:22.017Z [INFO] language: pt-BR
2026-12-06T14:23:22.017Z [INFO] efficiency: ecoqos-requested, throttled
2026-12-06T14:23:22.198Z [INFO] core 0.1.0 ready
2026-12-06T14:23:22.200Z [INFO] start at login: not changed (VITALIS_NO_LOGIN_ITEM is set)
2026-12-06T14:23:22.211Z [INFO] tray icon added {D975F777-A59E-4658-9FA4-E622C3DB259B}
2026-12-06T14:23:22.217Z [INFO] tray icon added {6076545C-7F21-4A8A-B6D8-8D66F958E15B}
2026-12-06T14:23:22.221Z [INFO] tray icon added {397B0366-44AF-4B82-A1E7-3B762E7B5EA6}
2026-12-06T14:23:22.225Z [INFO] tray icon added {1EFF1A43-44B1-4703-9699-EE65BD19C1A4}
2026-12-06T14:23:22.231Z [INFO] tray icon added {FE9DE27F-7A8D-4422-B1EA-2B367D468D43}
2026-12-06T14:23:22.234Z [INFO] tray icon added {E66F866D-FE30-4C87-8F48-3CD904A39B96}
2026-12-06T14:23:22.234Z [INFO] tick every 5000 ms
2026-12-06T14:23:22.266Z [INFO] first-run hint shown
2026-12-06T14:25:57.390Z [INFO] resident stop
```
