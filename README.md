<p align="center">
  <img src="assets/branding/logo.png" width="160" alt="xone Wireless logo">
</p>

# xone Windows Wireless

An experimental C++ bridge for the Xbox Wireless Adapter on Windows 11.
Connect supported Xbox Wireless Headsets and Series controllers through the
adapter while Windows uses its existing Xbox GIP and audio drivers.

**Current release: `0.1.0-rc.7`** — see the [release notes](docs/releases/RELEASE-rc.7.md).
**[Download RC.7 installer for Windows x64](https://github.com/Ktoto59/xone-windows-wireless/releases/download/v0.1.0-rc.7/xone-windows-wireless-0.1.0-rc.7-Setup-x64.exe)**
| [Installation and removal](docs/INSTALL.md)
| [Known limitations](docs/LIMITATIONS.md)
| [Troubleshooting](docs/TROUBLESHOOTING.md)
| [Architecture diagrams](docs/ARCHITECTURE.md)
| [Documentation index](docs/README.md)

The [RC.7 release](https://github.com/Ktoto59/xone-windows-wireless/releases/tag/v0.1.0-rc.7)
includes Setup, runtime/source archives and SHA256 checksums.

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
uses separate bounded control/media queues and prioritizes waiting service data;
expired audio can be discarded without treating it as a lost radio connection.
The host manages device lifecycle through shared memory and Windows events.
See [component, thread and connection diagrams](docs/ARCHITECTURE.md) for details.

## RC.8.3

RC.8.3 defaults to MMCSS P3 and retains P6 as a selectable profile. The public
build exposes device, recovery and MMCSS status in RAM. The local Diagnostic
build also provides audio timing counters and snapshot comparisons. See the
[RC.8.3 release notes](docs/releases/RELEASE-rc.8.3.md) and
[build instructions](docs/INSTALLER.md#build).

## What changed in RC.7

P6 is the default. Receiver threads for endpoints `0x84` and `0x85` and the
Media TX worker use MMCSS Pro Audio at `AVRT_PRIORITY_NORMAL`.
Session/main runs without MMCSS. Native USB/Core retains its existing scheduling.
The installer runs P6 directly. For development, an explicit `XONE_AUDIO_PROFILE`
value from `P0` through `P5` selects another supported profile.

RC.7 carries the audio and USB/IP recovery changes from the hardware-tested P6
preview, plus verified reconciliation of renumbered Microsoft OEM INFs. Runtime
counters and bounded local error diagnostics are available. The public runtime
ships with packet tracing disabled.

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

## Quick start

1. On Windows 11 x64, connect the adapter and stop any bridge running from a
   development checkout or a different installation.
2. Download and run `xone-windows-wireless-<version>-Setup-x64.exe` as your
   normal Windows user. Approve the separate administrator prompt for setup.
3. Let Setup prepare WinUSB, verified adapter RAM firmware and the signed USBip
   dependency. Restart Windows or reconnect the adapter if requested.
4. Turn on the device. For first pairing, activate pairing on the device and
   briefly press the adapter's pairing button. Later, use ordinary power-on.
5. Choose the desired headset playback/microphone endpoint in Windows or your app.
   A newly connected headset does not change your default audio selection.

Setup remembers start-now and sign-in startup choices. Upgrade with the same
Windows account and in the existing installation folder. If P6 Preview is active,
first use its `Restore-Stable` action. Keep the adapter in its original USB port
and retain its private configuration and recovery data.

**Stop xone Wireless** restores the saved Microsoft driver and pauses startup.
**Start xone Wireless** selects WinUSB and restores the saved startup choice.
Driver changes request UAC. Follow any reconnect or restart instructions shown.
See [the installation and upgrade guide](docs/INSTALL.md).

The invisible host runs in the installing user's session. No Python installation,
resident PowerShell, tray application or test-signing mode is required. Remove it
through Windows **Installed apps**, keeping the adapter connected. Read the
[full guide](docs/INSTALL.md) before installing or migrating an existing setup.

## Important limitations

- **Do not update headset or controller firmware through the bridge, including
  over-the-air updates offered by Xbox Accessories.** Stop the bridge and use a
  physical USB data cable with the manufacturer's supported update procedure.
  The virtual wired appearance does not make this transport update-compatible.
- The physical adapter is dedicated to this bridge while bound to WinUSB. Its
  stock wireless driver cannot serve other devices in parallel on that adapter.
- USBip remains part of the transport. The project supplies user-mode software,
  not a replacement certified wireless kernel driver. Project EXEs are unsigned;
  the Windows and upstream USBip kernel drivers are signed.
- Xbox Accessories may show **Connected** instead of a wireless battery level.
  Device detection/settings do not imply support for every Accessories operation.
- Controller audio-jack streaming and stock-equivalent wireless authentication/
  encryption are not implemented or established for the raw USB/GIP route.
- Tested on one development PC. Fresh-PC hardware setup/restoration, long-duration
  voice/music use and broad sleep/resume behavior still need validation.

See [all limitations](docs/LIMITATIONS.md), including update instructions and the
difference between adapter RAM firmware and updating a headset.

## Development and privacy

RC.7 is built from the tagged `audio-recovery-stock-driver` release commit.
The installed runtime and background manager are C++. Development uses the
Python reference with complete source call tracing and a separate anomaly log;
see [development sessions](docs/DEVELOPMENT.md#development-session).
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
directories; see [privacy notes](docs/PRIVACY.md).

GPL-2.0-or-later; third-party notices are preserved. This community research
project is not affiliated with or endorsed by Microsoft or Xbox.
