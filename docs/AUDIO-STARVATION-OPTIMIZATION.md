# Audio-path optimization in 0.1.0-rc.8.2-preview.1

The audited RC.7 commit was `eaab350452a186fd1ff8798cb8950d16b011b411`.
This build starts from the local RC.8.1 commit
`c9a8b194c018a5fe3857b5432bbd4f589038769f`. That base verifies and stops the
owning runtime before Setup replaces files and disables Native USB disk
journals in production.

## Changes

| Item | Implementation |
| --- | --- |
| FIX-01 | WinUSB reuses events and OVERLAPPED structures. RX allocates buffers at worker start. TX reuses one operation under the existing write mutex. |
| FIX-02 | Endpoints `0x84` and `0x85` each queue four reads in WinUSB and own one spare buffer. The Receiver retires reads in submission order and rearms before parsing. Shutdown cancels all outstanding requests before waiting for them to finish. `XONE_USB_RX_DEPTH` accepts `1`, `2`, `4` and `8`. Invalid values use depth 1 and appear in status. |
| FIX-03 | Receiver parses and classifies GIP before taking the queue mutex. Session reuses the decoded packets. Receiver and Native USB fill preallocated drain batches. |
| FIX-04 | RX, Native USB outbound requests and physical TX results signal Session's auto-reset event. Host and radio stop events share that wait. The periodic tick handles timers, legacy stop files and the legacy broker transport. |
| FIX-05 | The existing MT76 framing code writes directly into the owning WLAN packet buffer. The TX results container is reused. Endpoint `0x04` still sends one physical operation at a time. |
| FIX-06 | Native USB uses a fixed wait-handle array. Each parser pass handles up to 32 framing steps and each send handles up to 32 KiB per client. Ready work resumes after the next audio tick. A blocked write waits for FD_WRITE and an incomplete input frame waits for FD_READ. |
| FIX-07 | The existing RAM snapshot exposes `Radio.AudioScheduling`. Audio Core's existing counters remain available in `Slots`. |

P6 is the default. Receiver `0x84`, Receiver `0x85` and Media TX use MMCSS
Pro Audio / NORMAL. Session/main uses normal scheduling. Native USB keeps its
existing registration.

## Diagnostics and limitations

- Per-endpoint counters include `Depth`, `MinPendingObserved`, `NoPendingRuns`,
  `MaxUserRearmUs`, `MaxUserCompletionToEnqueueUs`, `SubmissionErrors` and
  `CancelDrainErrors`. Pending reads are sampled after observing a result and
  before rearming. One spare per endpoint covers the sole dispatching reader.
- Shared counters include `InvalidRxDepth`, `RxMediaDrops`,
  `RxControlHighWater`, `TxMediaQueueDrops`, `MaxWriteMutexWaitUs`,
  `TxDrainErrors`, `MaxUserSessionWakeUs`, `MaxUserRxToSessionUs` and
  `MaxSessionBatchUs`. They describe the current radio process and follow the
  existing status cadence.
- Timing reflects user-mode observations. `MaxUserRearmUs` measures from
  observing the USB result to returning from resubmission. Depth counts
  requests submitted to WinUSB. RAW_IO is off, and the preview has no
  measurements of host-controller scheduling or on-wire timing.
- Remaining GIP encoding allocations, the copy from the recv buffer, and
  larger router or queue redesigns are deferred. Physical adapter unplug,
  radio restart and selective suspend need testing on hardware.

Run the following PowerShell commands promptly after hearing an artifact,
while the bridge is still running. Adjust `$xoneRoot` for a custom install.

```powershell
$xoneRoot = Join-Path $env:LOCALAPPDATA 'Programs\xone-windows-wireless'
$xone = (& (Join-Path $xoneRoot 'scripts\Get-ControllerStatus.ps1') -Json | Out-String) | ConvertFrom-Json
[ordered]@{
    CapturedAt = (Get-Date -Format o)
    Radio = $xone.Radio.AudioScheduling
    Slots = @($xone.Slots | Where-Object UsbImported | Select-Object Pid, MailboxDroppedAudio, MaxTimerLatenessUs, MaxTxCompletionDispatchUs, MaxUsbReplyFlushUs, RenderTxExpired, RenderTxFailed, CaptureDroppedFrames)
} | ConvertTo-Json -Depth 8
```

## Verification

- Windows x64 release build with P6 and disk journals and tracing disabled.
- RX-pool tests for depths 1/2/4/8, immediate and pending completion, FIFO,
  safe rearm, partial startup, disconnect and shutdown. A local Windows named
  pipe checks overlapped waits, `CancelIoEx` and drain.
- Session, WLAN/GIP, bounded queues, lifecycle barriers, TX results, RAM IPC
  and MMCSS unit tests. Loopback USB/IP tests cover split TCP frames, work that
  spans several batches, event-driven outbound dispatch and worker teardown.
- Synthetic setup preflight, recovery and mode-switch tests. Inno Setup build
  and comparison of its extracted files and the runtime ZIP with the
  release manifest.
- Hardware stability remains `PENDING_MANUAL_VALIDATION`.

## Install and roll back

1. Verify the Setup SHA-256. Leave the adapter in its existing USB port and
   close apps using the headset. Keep a private copy of `config`,
   `work/binding-state.json` and the driver backup recorded there.
2. Run Setup as the same Windows user and select the installed RC.7 directory.
   Approve the elevation prompt for preparation and keep the existing startup
   choices. If the adapter was in Microsoft driver mode, use **Start xone
   Wireless** to select WinUSB. **Stop xone Wireless** restores the saved driver.
3. To roll back, close audio apps. From the installation directory run
   `powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\Setup-Action.ps1 -Action Stop`.
   After it exits, run the original RC.7 Setup in that same directory.
   Keep the existing installation and its private data.

Architecture references include the completion-driven Linux xone receive path,
the GDK's bounded buffer and completion-event example, and Microsoft's WinUSB
and audio scheduling guidance. [Linux xone RX URBs](https://github.com/medusalix/xone/blob/master/transport/dongle.c)
[SimplePlaySoundStream](https://github.com/microsoft/Xbox-GDK-Samples/blob/main/Samples/Audio/SimplePlaySoundStream/SimplePlaySoundStream.cpp)
[WinUSB pipe policies](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/winusb-functions-for-pipe-policy-modification)
[Low Latency Audio](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/low-latency-audio)
[MMCSS](https://learn.microsoft.com/en-us/windows/win32/procthread/multimedia-class-scheduler-service)
