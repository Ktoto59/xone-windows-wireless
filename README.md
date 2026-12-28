<p align="center">
  <img src="assets/branding/logo.png" width="160" alt="xone Wireless logo">
</p>

# xone Windows Wireless

**[Download the Windows 11 x64 installer · v0.1.0](https://github.com/Ktoto59/xone-windows-wireless/releases/download/v0.1.0/xone-windows-wireless-0.1.0-Setup-x64.exe)**

[Stable release and checksums](https://github.com/Ktoto59/xone-windows-wireless/releases/tag/v0.1.0) · [Install or upgrade](docs/INSTALL.md) · [Troubleshooting](docs/TROUBLESHOOTING.md) · [Limitations](docs/LIMITATIONS.md)

Use your Xbox Wireless Adapter with the 2021 and 2024 Xbox Wireless Headsets
and supported Series controllers. The background bridge discovers paired devices
automatically. Windows exposes each headset as a separate playback and microphone
device and handles controller input through its Xbox drivers.

## Get started

1. Connect one adapter. On an upgrade, keep it in the same USB port and use the
   same Windows account. Close any separate test build first.
2. Run **Setup** as your regular user and approve adapter setup when Windows asks.
   Keep the two startup options checked to start immediately and at sign-in.
   Follow the last screen if Windows needs a restart or the adapter needs reconnecting.
3. Turn on your device. For first pairing, put it in pairing mode and briefly
   press the adapter's pairing button. Select the headset under **Settings → System → Sound**
   or in your app.

**Start xone Wireless** in the Start menu switches the adapter to WinUSB.
**Stop xone Wireless** restores the saved Microsoft driver and pauses startup.
Setup preserves pairing, driver recovery data and explicit audio settings.
An upgrade in Microsoft driver mode stays in that mode until you choose Start.

The app runs without a tray icon or a terminal. Setup downloads missing verified
dependencies and asks for administrator approval. Project executables are unsigned.
Use Windows **Installed apps** to uninstall with the adapter connected.

> **Firmware updates require a USB data cable.** Stop the bridge before updating
> a headset or controller. Never start a firmware update through the virtual device.

## What's new in 0.1.0

The stable release pairs **MMCSS P3** with **USB/IP low-latency** for headsets.
It reduces a source of playback stalls under heavy CPU load. Controller imports
keep their existing settings. A [compatibility option](docs/TROUBLESHOOTING.md#headset-audio-under-cpu-load)
restores the earlier receive mode without changing the driver.

Setup now explains when to reconnect, restart or start the bridge manually.
The release runs without application logging or packet capture. Setup keeps
no PowerShell transcripts. You can query live status from memory.
Read the [release notes](docs/releases/RELEASE-0.1.0.md) for the hardware
test scope and remaining limitations.

## Supported hardware

| Device | Supported identity | Status |
| --- | --- | --- |
| External Xbox Wireless Adapter (slim) | USB `045E:02FE` | Physically tested; one adapter per PC |
| External Xbox Wireless Adapter (original) | USB `045E:02E6` | Enabled; hardware validation pending |
| Built-in Xbox Wireless radios | USB `045E:02F9`, `045E:091E` | Enabled; hardware validation pending |
| Xbox Wireless Headset 2021, green rim | RF `045E:0B31`, USB `045E:0B17` | Playback and pairing tested |
| Xbox Wireless Headset 2024 | `045E:0B32` | Playback and pairing tested |
| Xbox Series controller | RF `045E:0B13`, USB `045E:0B12` | Connection and input tested |

These are model IDs, not individual serial numbers. Supported devices are detected
dynamically: there is no compiled address allowlist or developer-specific device
mapping. The four adapter IDs follow the [upstream xone catalog](https://github.com/medusalix/xone/blob/master/transport/dongle.c). Other Xbox-compatible products and unknown adapter variants are not covered. Eight software association slots do not imply support for eight
simultaneous audio streams.

## How it works

```mermaid
flowchart TB
    device["Wireless headset / controller"]
    adapter["Physical Xbox Wireless Adapter"]
    bridge["C++ radio and per-device GIP / PCM bridge"]
    virtualUsb["usbip-win2 virtual USB bus"]
    drivers["Windows Xbox GIP and audio drivers"]
    apps["Games, voice apps and input APIs"]
    host["Background host"]

    device <-->|"Xbox wireless radio"| adapter
    adapter <-->|"Physical USB via WinUSB"| bridge
    bridge <-->|"USB/IP over TCP loopback"| virtualUsb
    virtualUsb <-->|"Virtual USB requests"| drivers
    drivers <-->|"Audio, microphone and input"| apps
    host -.->|"Owns radio process"| bridge
    host -.->|"Imports / detaches owned devices"| virtualUsb
```

Playback, microphone and service messages share the physical adapter. The bridge
uses separate bounded control/media queues and prioritizes waiting service data.
Expired audio can be discarded without treating it as a lost radio connection.
The host manages device lifecycle through shared memory and Windows events.
See [component, thread and connection diagrams](docs/ARCHITECTURE.md) for details.

## Important limitations

- The physical adapter is dedicated to this bridge while bound to WinUSB. Its
  stock wireless driver cannot serve other devices in parallel on that adapter.
- The transport uses Windows WinUSB and signed usbip-win2 0.9.8.1 kernel
  components. The community bridge runs in user mode.
- Xbox Accessories may show **Connected** instead of a wireless battery level.
  Device detection/settings do not imply support for every Accessories operation.
- Controller audio-jack streaming and stock-equivalent wireless authentication/
  encryption are not implemented or established for the raw USB/GIP route.
- Tested on one development PC. Fresh-PC hardware setup/restoration, long-duration
  voice/music use and broad sleep/resume behavior still need validation.

See [all limitations](docs/LIMITATIONS.md), including update instructions and the
difference between adapter RAM firmware and updating a headset.

## Development and privacy

The installed runtime and background manager are C++. Development uses the
Python reference with complete source call tracing and a separate anomaly log.
See [development sessions](docs/DEVELOPMENT.md#development-session).
[Build instructions](docs/INSTALLER.md),
[architecture](docs/ARCHITECTURE.md), [development checks](docs/DEVELOPMENT.md),
[changelog](CHANGELOG.md) and [upstream attribution](docs/UPSTREAM.md).
See the [repository map](docs/DEVELOPMENT.md#repository-layout) and
[script guide](scripts/README.md) for the supported entry points and research tools.

The repository and release payloads exclude real device addresses, captured
serials, user SIDs, local configurations, recordings, packet captures, private
driver backups and certificates. Setup downloads verified Microsoft packages
and adapter RAM firmware when required. Pairing and recovery state are generated
locally for each installation. Do not upload your complete `work/` or `config/`
directories. See [privacy notes](docs/PRIVACY.md).

## Credits and license

**Ktoto59** maintains xone Wireless. **OpenAI Codex** contributed as an AI
co-author to the audio investigation, implementation, tests and documentation
for v0.1.0. See [upstream credits and licenses](docs/UPSTREAM.md) for the work
this project builds on.

GPL-2.0-or-later. Third-party notices are preserved. This community research
project is not affiliated with or endorsed by Microsoft or Xbox.
