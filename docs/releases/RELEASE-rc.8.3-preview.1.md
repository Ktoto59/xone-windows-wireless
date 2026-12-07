# xone Windows Wireless 0.1.0-rc.8.3-preview.1

This Windows x64 preview defaults to P3, which registers Session/main for
MMCSS Pro Audio at NORMAL relative priority. P6 is selectable through
`scripts/Set-AudioSchedulingProfile.ps1 -Profile P6` and a graceful runtime
restart. Receivers and Media TX use Pro Audio / NORMAL in both profiles.

- RAM status reports observed MMCSS registration, worker CPU time,
  inter-thread delays, render deadline holds and RX clock waits.
- `scripts/Get-AudioSchedulingStatus.ps1` produces shareable JSON and compares
  cumulative counters across compatible snapshots.
- The Native USB timer ignores TX timeouts for render URBs without an active
  token. Receiver depth remains four on each endpoint.
- Setup updates the existing RC.8.2 installation. Its preflight preserves the
  adapter mode, settings, pairing, firmware and Microsoft driver backup.
  Production binaries compile out packet tracing, AudioTrace and disk journals.

Verify the unsigned Setup's SHA-256 before running it. The report includes
commands for updating, switching profiles, collecting diagnostics and rolling
back. [Session/main scheduling report](../AUDIO-SESSION-MMCSS-OPTIMIZATION.md)

Hardware status is `PENDING_MANUAL_VALIDATION`.
