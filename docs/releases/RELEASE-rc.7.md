# xone Windows Wireless 0.1.0-rc.7

RC.7 promotes the hardware-tested P6 Preview configuration into the Windows
x64 installer. Receiver threads for endpoints `0x84` and `0x85` and Media TX
use MMCSS Pro Audio at `AVRT_PRIORITY_NORMAL`. Session/main stays off and
Native USB/Core uses its existing scheduling. Setup activates P6 by default.
Explicit `XONE_AUDIO_PROFILE=P0` through `P5` remain available for development.

The C++ bridge connects supported Xbox Wireless Headset 2021/2024 and Series
controllers to Windows 11 x64 over an Xbox Wireless Adapter using WinUSB and
the signed usbip-win2 virtual bus. The slim `045E:02FE` adapter has hardware
validation. The original `045E:02E6` and built-in `045E:02F9` and `045E:091E`
are enabled with hardware validation pending.

## Install or upgrade

Verify Setup against the SHA-256 file, keep the adapter in its configured USB
port and run Setup as the installing Windows user. Upgrade in the same folder
and keep private pairing, configuration and original recovery data. If running
RC.7 Preview, first run `Restore-Stable` from its own manager. Setup preserves
the existing adapter mode during upgrade and reconciles OEM INF renumbering
against the verified original driver backup. **Start xone Wireless** selects
WinUSB. **Stop xone Wireless** restores the saved Microsoft driver and pauses
automatic startup. Uninstall with the adapter connected.

Setup and the runtime archive exclude vendor CABs, firmware, private data and
research tools. Setup verifies and downloads missing dependencies. The
production build keeps bounded lifecycle/error logs and runtime counters with
per-packet tracing disabled. Project executables are unsigned.

See [installation, upgrade and removal](../INSTALL.md) and
[known limitations](../LIMITATIONS.md). When reading these notes on GitHub,
use the [RC.7 installation guide](https://github.com/Ktoto59/xone-windows-wireless/blob/v0.1.0-rc.7/docs/INSTALL.md).
Use a physical USB data cable for headset/controller firmware updates.

## Validation

The P6 Preview was used under heavy PyCharm activity. The user reported two
barely noticeable pauses, no crackling or distortion, and responsive Windows.
The release build has software and installer smoke coverage. Hardware
validation of this Setup and broad reconnect/suspend coverage remain pending.
