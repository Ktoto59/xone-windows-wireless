# Session/main scheduling in RC.8.3 Preview


RC.8.3 exposes detailed audio scheduling counters and snapshot comparison in
the Diagnostic build. Use the [Diagnostic build instructions](INSTALLER.md#build)
to reproduce the instrumentation described below. The public build reports
`AudioTelemetryEnabled = false` and continues to report basic device status,
the selected and applied profile, and MMCSS registration results.

The Windows x64 preview is `0.1.0-rc.8.3-preview.1` on
`audio-starvation-optimization`, based on `7771ca6102ac49399aa765b753b966e0b767040f`.
The final Git SHA is `BaseCommit` in the `release-manifest.json` in Setup
and both ZIPs. Hardware status is `PENDING_MANUAL_VALIDATION`.

## Profiles

| Worker | P3, default | P6 |
| --- | --- | --- |
| Receivers 0x84 and 0x85 | Pro Audio / NORMAL | Pro Audio / NORMAL |
| Media TX | Pro Audio / NORMAL | Pro Audio / NORMAL |
| Session/main | Pro Audio / NORMAL | Off |
| Native USB / Audio Core | Existing Pro Audio registration for audio devices | Same |

Profile precedence is an explicit `XONE_AUDIO_PROFILE` in the host's
environment, then `AudioProfile` in `config/devices.local.json`, then the P3
release default. The radio inherits the host environment on every launch
through `CreateProcessW`. Scheduled startup reads the same installation's
config. Existing named profiles and development switches keep their semantics.

`Profile.Applied` requires observed registration and relative-priority
results for the four profile-controlled workers. `Pending` indicates a worker
whose startup has yet to publish; `Degraded` indicates a mismatch, and
`Invalid` indicates an invalid explicit selection. Native USB reports its
own registration per slot. It uses the task's default relative priority and
reports `null` for the separate priority request and result. `ActiveAtStartup`
includes the result of any rollback. A priority error triggers same-thread
revert. A revert error appears as `RollbackError` and the scope retries the
revert at exit.

## Concurrency review

| Component | Result |
| --- | --- |
| Receiver, RadioEventQueue, ControlMediaQueue | Each endpoint thread owns its RX pool. It rearms before parsing and taking the event queue mutex. Reliable lifecycle messages precede media. Session services remaining RX work without waiting for another signal. |
| Session and RadioTxQueue | Session owns the client table and verifies WCID and RF epoch before routing results. The TX worker releases the queue mutex before the sender, and cancellation and join occur outside it. Polling exchanges the completed batch once. |
| NativeUsbOutput, Core and the Raw GIP routers | Session owns route creation and destruction; the USB worker owns Core state. The existing mutex protects mailbox and outbound handoffs. Teardown releases it before joining. Reimport cancels old pending URBs and clears outbound state. Tokens advance across imports and the RF epoch guards replacement of a peer at a reused WCID. |
| WinUsbTransport and shutdown | The write mutex serializes the shared OUT operation and precedes the timeout-policy mutex. Cancellation drains outstanding IO before buffer, event or handle release. Session joins TX before removing routes; Receiver drains its reads before WinUSB destruction. Setup and the host use the existing process-identity and graceful stop barriers. |
| Wake events | Work is published before signal. Session's auto-reset event coalesces RX, outbound and completion notifications while their queues retain work. Core resets its mailbox event under the queue mutex when empty. Stop is in the wait set and periodic ticks service timer work and legacy paths. A delayed signal following a drain can cause one extra pass. |
| New diagnostics | Aggregates belong to their processing thread. RX and Media TX publish immutable startup observations with release/acquire. Status samples CPU through the owning thread handle. JSON serialization runs outside the queue mutexes. |

Fixed a timer mismatch in Native USB. `Core::wake_at()` included the
five-second placeholder deadline of a render URB behind the queue head,
even without a TX token. `Core::tick()` could service that timeout only
after the URB acquired a token. An expired placeholder could repeatedly
wake the worker without progress. The timer now uses the same predicate
as tick and continues to honor the head's media deadline.

Synchronous radio control and Media TX still contend for the OUT write
mutex. Session can also wait for an existing worker during route teardown.
The reviewed paths showed no reverse lock ordering. Hardware testing is
needed to measure P3's effect on latency, audio and system responsiveness.

## RAM fields

Status uses the existing cadence, about two seconds in routine operation.
CPU time sums user and kernel time in 100 ns units. Session and Core report
loop iterations. The compact script reads the package version from the
installation manifest and computes snapshot age from monotonic uptime.

| Delay | Observation |
| --- | --- |
| `CoreToSession` | Audio Core appends an outbound request → Session takes the Native USB batch. |
| `SessionToTxQueue` | Session takes the batch → Radio TX accepts the work. |
| `TxQueueToStart` | Radio TX accepts the work → its worker starts the USB sender call. |
| `TxOperation` | Sender call starts → the user-mode sender returns, including its write-mutex wait and cancellation handling. |
| `TxResultToSession` | Sender returns → Session takes the result for a current RF epoch. |
| `SessionToCoreMailbox` | Session begins routing the result → inserts the completion in the Core mailbox. This measurement is aggregated when Core reads the message. |
| `CoreMailboxToDispatch` | Mailbox insertion → Core attempts to handle the completion, including messages whose token it has since invalidated. |

The first five measurements appear in `Radio.AudioScheduling.Delays`.
The other two appear in `Slots[].SchedulingDelays`. Each stage counts only
audio requests reaching its endpoints once. Returned sender errors count
where applicable. `Count` is the sample count, `MaxUs` is rounded up to
microseconds, and `Over1ms` through `Over32ms` count strict cumulative
exceedances. The existing queue-wait fields retain their work-construction and dequeue boundaries.
The USB observations describe the user-mode sender, with RF delivery and
Windows scheduler ready time outside the measurement.

- `RenderBlockedByTx` measures a continuously held render head when further
  render work is queued or at least eight frames remain buffered. The episode
  starts at the next render deadline or the first observation of further work,
  whichever comes later. It is counted once after it closes with positive
  duration. `Episodes`, `MaxUs`, `TotalUs`, and the 8/16/32 ms thresholds
  describe closed episodes. The outcome counts distinguish completion, expiry,
  cancellation, failure, reset, reimport, detach and teardown.
- `RenderWaitingForRxClock` starts when render is due with eight staged frames
  and the existing RX clock/credit check blocks the send. It ends on resume,
  loss of the waiting work or reset. `OverPeriod` uses the period at entry.
  `RephasesOnResume` counts a rephase on the same pass that resumes sending.
  The duration follows Core's existing observations and the rephase count
  records co-occurrence.

RAM cells can have different publication ages. Comparison checks radio PID and
start time, slot association and generation, and Radio TX RF epoch. Counters
missing in either snapshot are omitted and decreases produce a null delta.
Each snapshot retains its own maxima.

## Profile switching and diagnostics

From the installation directory, typically
`$env:LOCALAPPDATA\Programs\xone-windows-wireless`, restart the host and radio
through their ordinary scheduled-task controls:

```powershell
.\scripts\Set-AutomaticBridge.ps1 -Mode Stop
.\scripts\Set-AudioSchedulingProfile.ps1 -Profile P6
.\scripts\Set-AutomaticBridge.ps1 -Mode Start
```

Repeat with `-Profile P3` to return to P3. The commands retain the current
driver binding. If an explicit `XONE_AUDIO_PROFILE` was configured for the
host, update or remove it at its original source. After startup, confirm
`Profile.Selected` and `Profile.Applied`. For P3 expect
`Workers.Session.PrioritySet` to be true. For P6 expect
`Workers.Session.RequestedMode` to be `off`.

```powershell
.\scripts\Get-AudioSchedulingStatus.ps1 | Set-Clipboard
```

To compare two snapshots:

```powershell
$before = .\scripts\Get-AudioSchedulingStatus.ps1 | ConvertFrom-Json
# Run the workload and wait for the next RAM status publication.
.\scripts\Get-AudioSchedulingStatus.ps1 -Previous $before | Set-Clipboard
```

## Upgrade and rollback

Close applications using the headset and verify the Setup SHA-256. Run RC.8.3
Setup as the same Windows user and choose the existing RC.8.2 directory.
Setup's preflight stops the owned runtime before replacing files. Keep the
existing startup option and adapter mode. If the adapter is already using
WinUSB and the host remains stopped after updating, run
`.\scripts\Set-AutomaticBridge.ps1 -Mode Start` from that directory.

To roll back, close audio applications and stop the managed runtime:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\Setup-Action.ps1 -Action Stop
```

Run the previous `xone-windows-wireless-0.1.0-rc.8.2-preview.1-Setup-x64.exe`
as the same user in the same directory. RC.8.2 defaults to P6. Its explicit
environment override still takes precedence.

## Verification and files

Checks cover the production x64 build and 41 Session tests, bounded queues and
lifecycle barriers, real Pro Audio NORMAL registration, P3/P6 inheritance,
MMCSS failure and rollback, Win32 cancel/drain, coalesced wake, delay
thresholds and duplicate accounting, render timeout and blocking, seven
USB/IP loopback tests, RAM IPC and Windows PowerShell 5.1. Setup preflight was
tested with synthetic processes. Setup payload, runtime ZIP and source ZIP
are verified against release manifests. Actual installation, driver binding
and hardware stability are for manual validation.

Implementation files include `src/experimental_mmcss.hpp`,
`src/scheduling_status.hpp`, `src/main.cpp`, `src/background_host.cpp`,
`src/appliance_config.hpp`, `src/session.*`, `src/radio_tx_queue.hpp`,
`src/raw_gip.hpp`, `src/{auto_gip_router,native_device_route,raw_gip_router}.hpp`
and `src/usbip_native_{core,output}.*`. Operations use
`scripts/Get-AudioSchedulingStatus.ps1`, `scripts/Set-AudioSchedulingProfile.ps1`
and `scripts/Setup-Helpers.ps1`. Build and package changes are in
`scripts/Build-Appliance.cmd`, `scripts/Build-Installer.ps1`,
`scripts/Package-Release.ps1`, `scripts/Test-Installer.ps1` and
`installer/xone-windows-wireless.iss`. Use
`git diff --name-only 7771ca6102ac49399aa765b753b966e0b767040f HEAD` for the
full list including tests and release notes.
