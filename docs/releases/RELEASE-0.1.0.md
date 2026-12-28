# xone Wireless 0.1.0

The first stable Windows 11 x64 release for supported Xbox Wireless Headsets
and Series controllers. It builds on [RC.8.3](RELEASE-rc.8.3.md).

**[Download Setup for Windows 11 x64](https://github.com/Ktoto59/xone-windows-wireless/releases/download/v0.1.0/xone-windows-wireless-0.1.0-Setup-x64.exe)**

[SHA-256 checksums](https://github.com/Ktoto59/xone-windows-wireless/releases/download/v0.1.0/SHA256SUMS-0.1.0.txt) · [Installation](../INSTALL.md) · [Limitations](../LIMITATIONS.md)

## Headset audio under CPU load

P3 keeps the radio session, both receive workers and the media transmitter
on MMCSS Pro Audio. Each supported headset import now explicitly requests
`low-latency` from [usbip-win2 0.9.8.1](https://github.com/vadimgrn/usbip-win2/releases/tag/v.0.9.8.1).
This uses the driver's event-driven receive path and avoids waiting for a
dedicated receive thread on that path. The native USB audio worker retains
its Pro Audio registration. Controllers keep the driver's default mode.

During a one-minute trace with audible stutter on the earlier setup, all eight
long transmit waits overlapped CPU scheduling delays in the USB/IP receive path.
In a separate four-minute trial with the new mode on a 2024 headset and a slim
`02FE` adapter, the listener reported clean playback during heavy load. The
headset stayed imported throughout. This was one PC, a trial host and a listening
check. No audio was recorded. Results may vary with the workload and hardware.

An expired render now wakes the USB worker to return the correct per-packet
errors even if all other input stops. A final disconnect clears the imported
flag. Diagnostic builds also report late render refills and gaps between
submissions in memory.

## Installation and upgrade

1. Leave the adapter connected. Close any separate test build. Run Setup as
   the same Windows user and approve the adapter step.
2. Keep the startup options you want. Follow the final screen if Windows
   needs a reboot or the adapter needs reconnecting. An upgrade in Microsoft
   driver mode leaves the bridge stopped until you choose **Start xone Wireless**.
3. Power on the device and select the headset in Windows Sound settings.
   For a new pairing, put the device in pairing mode and press the adapter button.

The installer preserves pairing, explicit profile choices and the original
driver backup. Use [the compatibility setting](../TROUBLESHOOTING.md#headset-audio-under-cpu-load)
to select `zero-copy` for headsets without reinstalling a driver. **Stop xone
Wireless** restores the saved Microsoft driver for normal adapter use.

## Privacy and scope

- The public runtime has no application journals, packet capture, audio
  traces or crash-stack files. Setup and mode switching use temporary replies
  without PowerShell transcripts. Live operational status stays in memory.
- Project executables are unsigned. Setup uses Windows WinUSB and the signed
  upstream USBip dependency. Keep Secure Boot enabled.
- Never update headset or controller firmware through the bridge. Stop it
  and use a physical USB data cable. Controller jack audio is unsupported.
- The 2021 headset uses the same new default. Long voice calls, shader
  compilation, sleep/resume and other adapters still need wider hardware testing.

The [release page](https://github.com/Ktoto59/xone-windows-wireless/releases/tag/v0.1.0)
also provides the runtime and corresponding source ZIPs. Most users need only Setup.
