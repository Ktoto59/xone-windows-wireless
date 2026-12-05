# xone Windows Wireless 0.1.0-rc.8.2-preview.1

This Windows x64 preview reduces the amount of work between USB reads and lets
Session/main service radio work as it arrives. The target scenario is short
audio interruptions during CPU spikes, such as PyCharm project indexing.

- Endpoints `0x84` and `0x85` each queue four WinUSB reads. Buffers, events and
  operation contexts are reused. RAW_IO remains disabled.
- Session/main wakes for RX, Native USB outbound work and physical TX results.
  Native USB services buffered TCP requests and writes in bounded batches.
- P6 remains the default. The RAM snapshot exposes queue and user-mode latency
  counters through `scripts/Get-ControllerStatus.ps1 -Json`.

Run Setup in the existing RC.7 folder as the installing Windows user. Setup
retains the adapter mode, pairing, configuration and original Microsoft driver
backup. To roll back, stop the preview runtime and run the original RC.7 Setup
in the same folder. See the [optimization report](../AUDIO-STARVATION-OPTIMIZATION.md)
for precise steps and the diagnostics command.

The release package is unsigned. The production build disables packet tracing,
audio tracing and disk journals. Software validation covers the release build,
RX and TX operation lifetimes, queue behavior and USB/IP framing.
Hardware stability remains `PENDING_MANUAL_VALIDATION`.
