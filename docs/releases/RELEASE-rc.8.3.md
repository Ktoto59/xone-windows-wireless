# xone Windows Wireless 0.1.0-rc.8.3

Windows x64 release candidate. These changes are relative to the previous
public release, [0.1.0-rc.7](https://github.com/Ktoto59/xone-windows-wireless/releases/tag/v0.1.0-rc.7).

## Audio stability

- WinUSB RX uses preallocated operation pools with four pending reads per
  endpoint, reusable USB buffers, events and OVERLAPPED contexts. RX rearms
  before GIP parsing, reducing allocations and lock contention.
- Session/main wakes on queued work and joins both receiver workers and
  Media TX in MMCSS Pro Audio / NORMAL in P3. Native USB Audio Core retains
  its existing Pro Audio registration. Native USB bounds TCP processing per
  pass so it can also service time-sensitive audio work.
- Inter-thread scheduling latency improved in the observed sessions. Audio
  Core also avoids repeated wakeups for expired render requests it cannot
  service while a TX token is active.

## Diagnostics

The public build compiles out extended audio telemetry. Core device status,
MMCSS registration and applied profile, USB errors and recovery remain
available over RAM IPC.

The optimized Diagnostic build can be built from the same source. It adds
RAM snapshots for inter-thread latency, threshold overruns, TX-token blocking,
RX-clock waiting, PCM continuity and worker CPU time. Use
`Get-AudioSchedulingStatus.ps1` to capture and compare snapshots. Both
profiles keep packet tracing and disk journals off and use the same audio
scheduler and transport settings. See [building both profiles](../INSTALLER.md#build).

## Installation and rollback

Setup stops the owning runtime before replacing files. Upgrade in the same
folder to retain pairing, configuration, adapter mode and the original
Microsoft driver recovery backup. P3 is the default. Use
`Set-AudioSchedulingProfile.ps1 -Profile P6` and restart the runtime through
the normal controls to select P6. Existing explicit profile overrides carry
forward. **Stop xone Wireless** pauses automatic startup and restores the
saved Microsoft driver. See the [installation and rollback instructions](../INSTALL.md).

Setup is unsigned. Compare the downloaded installer against the SHA-256 list.

## Validation

The owner smoke-tested RC.8.3 Preview.1 with the Xbox Wireless Headset 2024
while opening and indexing a large PyCharm project. The run had one brief
pause and no pronounced stuttering or crackling. Brief pauses remain possible
under high system load.

| Observed maximum | RC.8.2 / P6 | RC.8.3 Preview.1 / P3 |
| --- | ---: | ---: |
| Session wake | 30,221 µs | 92 µs |
| RX to Session | 30,242 µs | 135 µs |
| Session batch | 12,189 µs | 1,518 µs |
| TX completion dispatch | 8,404 µs | 110 µs |
| Render lateness | 15,266 µs | 1,331 µs |
| Radio audio gap | 16,503 µs | 16,276 µs |

The measurements came from separate usage sessions with different builds and
profiles. They do not isolate the effect of any single scheduling change.
The owner recorded `MANUAL_SMOKE_PASS` for Preview.1. Release installer smoke,
extended operation, reconnect, physical adapter removal and sleep/resume were
outside that run. See the [validation report](RC.8.3-VALIDATION.md).

The slim Xbox Wireless Adapter `045E:02FE` has prior hardware coverage. Hardware
validation remains pending for `045E:02E6`, `045E:02F9` and `045E:091E`. See the
[compatibility limits](../LIMITATIONS.md). Use a physical USB data cable for
headset and controller firmware updates.
