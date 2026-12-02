# Offline native cost cohorts

Use the already pinned Python executable from the paired plan. This collector
uses Python's standard library and starts no player, recorder, ETW session or GPU
work. Supply immutable stderr and the original recorder receipt with their SHA256
pins; output must be fresh:

```powershell
& $Python Tests/Tools/Water/Performance/score_water_window.py `
  --trace $Trace --trace-sha256 $TraceSha `
  --run-nonce $Nonce --run-id $RunId --boot-id $BootId `
  --startup-scene $StartupScene --water on `
  --capture $Capture --capture-sha256 $CaptureSha --output $FreshOutput
```

Use the **actual startup scene recorded by the frozen plan**; the example path
does not authorize a substitute recipe. Without `--capture`, the scorer can
report an independently bounded 30-second native completed-ready warmup followed
by a 60-second native-present cohort. That cohort is explicitly not display
linked. In either mode it requires stable owners, readiness, reference extent and
AA/VRS settings; frame gaps restart or reject the qualifying sequence.

Official 2.4.1 captures now request `--qpc_time`. The existing module retains
`qpcFrequency` from Windows' QPC-backed Stopwatch clock. The reader checks that
frequency against the native producer, requires the exact raw `CPUStartQPC`
header, and computes actual display times with Decimal arithmetic. Archived
relative-time captures remain readable but cannot establish a native clock join.
Unknown headers, missing CSV, ETW loss, dropped/unassigned frames, multiple
swapchains, short coverage and changed capture arguments remain unqualified.

The display window is central actual 60-second display coverage. Native rows
must bracket that entire window and retain consecutive exact frame/scope owners.
The scorer selects only actual present-call brackets strictly inside inward
rounded display boundaries. This associates native frames with a display-time
cohort; it does not equate PresentMon CPUStartQPC with an engine present call or
claim that a GPU stage executed entirely inside the display window.

`surfaceChainGpuCost` requires each selected frame's exact native timestamp
target, view, lifetime, command and query-pool owner, plus completed measured
ticks consistent with the recorded timestamp period and valid-bit width.
`surfaceRecordCpuCost` measures the independent Water-only Vulkan recording
range. `cpuPreparationCost` reports `SharedContactVisual` once per publication
and `WaterView` by exact view/settings; it does not invent a native target at
sealing or sum overlapping ranges. Elided ranges have no numeric duration.

`waterPassElision` reports only the actual WaterPass cumulative preparation/live
owner/command counters and active target booleans. It is not all engine Water
work or physical allocator accounting. `cpuWaterCost`, `allWaterGpuCost` and
`physicalAllocationBytes` remain null; overall reference acceptance remains
`Unverified`. Exit 2 means a partial/unverified report (including useful measured
subsets), exit 1 means rejected evidence. No current result authorizes a pass for
the full paired benchmark.

Run offline adversaries:

```powershell
& $Python Tests/Tools/Water/Performance/test_presentmon_display.py
& $Python Tests/Tools/Water/Performance/test_score_water_window.py
pwsh -NoProfile -File Tests/Tools/Water/Performance/Test-PresentMonOffline.ps1
```

The QPC schema follows the pinned tool's `--help` and upstream
[CsvOutput.cpp](https://github.com/GameTechDev/PresentMon/blob/v2.4.1/PresentMon/CsvOutput.cpp).
Tests use explicitly synthetic values and produce no native acceptance evidence.
