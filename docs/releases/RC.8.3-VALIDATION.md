# RC.8.3 validation

## Owner smoke test

The owner tested Preview.1 at `8ce61980bfba05dbfe033d17e1e12734c13f6e2b`
with the Xbox Wireless Headset 2024 under heavy CPU load while opening and
indexing a large PyCharm project. One brief pause was reported. The pronounced
stuttering and crackling heard with prior builds did not occur in this run.
The main scenario received `MANUAL_SMOKE_PASS`.

| Maximum, µs | RC.8.2 / P6 | RC.8.3 Preview.1 / P3 |
| --- | ---: | ---: |
| MaxUserSessionWakeUs | 30221 | 92 |
| MaxUserRxToSessionUs | 30242 | 135 |
| MaxSessionBatchUs | 12189 | 1518 |
| MaxStartLatenessUs | 23130 | 1360 |
| MaxTxCompletionDispatchUs | 8404 | 110 |
| MaxRenderLatenessUs | 15266 | 1331 |
| MaxMailboxDelayUs | 22802 | 1760 |
| MaxTimerLatenessUs | 1608 | 1236 |
| MaxWriteMutexWaitUs | 69 | 36 |
| MaxRadioAudioGapUs | 16503 | 16276 |

Selected and applied profiles were P3 with state Applied. All five workers
registered with MMCSS. Session/main, Receiver 0x84, Receiver 0x85 and Media TX
requested Pro Audio / NORMAL. Native USB Audio Core retained Pro Audio.

| Counter | RC.8.3 Preview.1 |
| --- | ---: |
| AudioPackets | 13094 |
| RenderPcmReceivedFrames | 105616 |
| RenderPcmCompletedFrames | 105552 |
| RenderPcmPendingFrames | 64 |
| RenderPcmDiscardedFrames, RenderPcmGapFrames, RenderPcmOrderErrors, RenderPcmUncertainFrames | 0 each |
| RenderRephases, RenderBlockedByTx.Episodes, RenderWaitingForRxClock.Episodes | 0 each |
| RenderTxExpired, RenderTxFailed, CaptureDroppedFrames, CaptureConcealedFrames | 0 each |
| MailboxDroppedAudio, RxMediaDrops, TxMediaQueueDrops | 0 each |
| TimerLate8ms, StaleAudioEvents, NoPendingRuns (both RX endpoints) | 0 each |
| SubmissionErrors, CancelDrainErrors, USB TX errors | 0 each |

`AudioStartGapBuckets = [0, 0, 13090, 3, 0, 0, 0]`. The main bucket contains
13,090 of 13,093 physical send intervals.

| Inter-thread stage | Maximum, µs | Over 1 ms |
| --- | ---: | ---: |
| CoreToSession | 104 | 0 |
| SessionToTxQueue | 59 | 0 |
| TxQueueToStart | 113 | 0 |
| TxOperation | 486 | 0 |
| TxResultToSession | 43 | 0 |
| SessionToCoreMailbox | 10 | 0 |
| CoreMailboxToDispatch | 93 | 0 |

Each stage recorded over 13,000 operations. Results come from separate real-use
sessions. The comparison cannot isolate MMCSS Session/main or the Audio Core
wake fix. USB completion measures an adapter write and does not establish
delivery over RF. The sample does not establish long-term stability,
absence of race conditions or compatibility beyond the tested devices.
Reconnect, physical removal and sleep/resume remain outside manual coverage.

## Release decision

The owner chose RC.8.3 as the baseline for further use and development after
the Preview.1 smoke test. The owner subsequently required the public profile to
compile out extended audio telemetry and reserved publication, the public tag,
and the remote main update until a short manual check of that installer.

## Compile-time scope

Release excludes the seven inter-thread delay measurements, Session wake and
batch timing, RX pending and rearm sampling, WinUSB lock-wait timing, TX timing
and gap histograms, Core wait episodes, PCM continuity accounting, timer and
mailbox timing, CPU time sampling and extended JSON snapshots.

Both builds retain RX arrival time and queue TTL, physical USB completion time,
media and URB deadlines, render and capture clocks, RF credits, PCM ownership
and per-slot completion bookkeeping. They also retain association IDs, USB
generations, import/close and snapshot counters, critical USB errors, MMCSS
registration and runtime shutdown signals. The existing IPC still publishes
device, host, radio and recovery status. No CPU or memory savings were measured.
