# Build the automatic C++ installer

See [INSTALL.md](INSTALL.md) for the end-user workflow.

The runtime package contains three executables (`xone-background.exe`,
`xone-probe-cpp.exe`, installation-only `xone-bind.exe`), setup/removal scripts,
licenses and short documentation. Device profiles are compiled into the radio
binary. The public packages exclude vendor CABs and firmware, Python, research
probes, private configurations and captured data.

On Windows 11 x64, Setup fetches missing prerequisites from their pinned
upstream locations, checks hashes and signatures, and selects inbox WinUSB for
a new installation. Updates retain a valid WinUSB or Microsoft stock binding.
Recovery uses the original verified driver backup and per-device registry
snapshots, including after Windows renumbers an OEM INF. The runtime uses the
static C/C++ runtime and inbox GIP/audio drivers. Internet access is required if
dependencies are missing, and setup requests UAC.
Setup applies two independent choices, **Start when I sign in to Windows** and
**Start as soon as setup is complete**. Both default to enabled on a fresh
installation. Upgrades remember the previous selections. When the adapter needs
a restart or reconnect, Setup defers launch and explains how to finish. An upgrade
in Microsoft driver mode leaves the bridge stopped. The unelevated startup action
reports `ready`, `stock` or `reconnect` to the wizard. Only a ready adapter with
no pending reboot can launch immediately.

Setup uses a [temporary directory](https://jrsoftware.org/inno-setup/documentation/topic_consts.htm)
for replies between the wizard and its PowerShell actions. Setup logging and
PowerShell transcripts are off. The wizard displays the failure stage directly.
The package check rejects development trace switches and transcript writers.

Autostart is a limited interactive-user Task Scheduler entry targeting the
C++ host, with no stored password. Registering
that entry does not itself launch the bridge. Start-now without autostart creates
an on-demand task without a sign-in trigger.

Before replacing files, Setup checks for active runtimes in all Windows sessions
and verifies access to present WinUSB adapter interfaces. It can stop the
installed host or an external RC.7 Preview through the runtime's own IPC after
verifying the host and radio identities. The radio must exit before Setup asks
the host to stop. If the runtime cannot be identified or stopped safely, close
the instance shown in the error using its own stop control, then run Setup again.
Setup validates existing recovery data before copying files and retains valid
pairing data, settings, and original driver backups when retrying an update.

The shipped setup scripts run automatically inside the installation workflow;
users do not have to execute them separately. Progress text identifies saving
preferences, preparing the adapter, applying startup settings and starting the
bridge. Setup adds Start/Stop mode-switching shortcuts and an uninstall shortcut. Start selects WinUSB and requests the limited host task;
Stop restores the owned Microsoft driver and pauses automatic startup until Start
is used again. The saved sign-in preference is retained. Driver changes request
UAC; the native runtime and sign-in task remain unelevated. See
[mode switching](INSTALL.md#switch-between-the-bridge-and-the-microsoft-driver).

The radio child is owned through a Windows job. Runtime USBip ports and process
identities belong to that host; removal does not kill arbitrary Python processes
or detach unrelated USB devices. Installer choices use Inno Setup's
[tasks](https://jrsoftware.org/ishelp/topic_taskssection.htm) and
[remembered task settings](https://jrsoftware.org/ishelp/topic_setup_useprevioustasks.htm).

## Build

From a clean checkout of `v0.1.0`, use Windows x64, Visual
Studio C++ Build Tools, a Windows SDK and Inno Setup.

```powershell
$Iscc = 'C:\path\to\ISCC.exe'
.\scripts\Build-Installer.ps1 -IsccPath $Iscc
.\scripts\Build-Installer.ps1 -IsccPath $Iscc -EnableDiagnostics
```

These commands build and run the short appliance tests before packaging. Use
`-SkipBuild` to package the last successful build of that profile from
the same checkout. `-LauncherDir` selects an explicit binary directory.
The packager checks the version, commit and build profile in the runtime
capabilities file and in each EXE. It requires P3 and low-latency defaults
in the capabilities file.
Build in a fresh checkout or move the staging directories aside before
repackaging.

| Profile | Native build mode | Object directory | Binary directory | Packages |
| --- | --- | --- | --- | --- |
| Release | `scripts\Build-Appliance.cmd --release` | `build/appliance-release` | `outputs/appliance-release` | `dist/` |
| Diagnostic | `scripts\Build-Appliance.cmd --diagnostics` | `build/appliance-diagnostic` | `outputs/appliance-diagnostic` | `dist/diagnostic/` |

Both profiles use MSVC `/O2`, P3, low-latency headset imports, four reads
per endpoint and RAW_IO off.
Compile-time `XONE_ENABLE_AUDIO_TELEMETRY` defaults to `0`. The Diagnostic
command sets it to `1` for the extra counters, timestamps and snapshots.
Both profiles have packet tracing, AudioTrace and runtime disk journals
disabled. Core device status, MMCSS registration, error and recovery state,
and host coordination use the same RAM IPC. Audio scheduling and the
transport configuration are the same in both builds.

The public files are the Setup EXE, runtime ZIP, source ZIP and SHA-256 list.
The local Diagnostic directory contains its own Setup EXE, runtime ZIP and
SHA-256 list. The runtime package uses an explicit allowlist. Each ZIP lists
its contents and their SHA-256 hashes in a manifest tied to the source
commit. The public source archive includes both build profiles. From its
extracted root, run either build command to rebuild the binaries. Both runtime
packages exclude private configuration, vendor firmware and Microsoft drivers.

## Validation boundaries

After building each profile, run `scripts\Test-ApplianceTransport.cmd --release`
or `scripts\Test-ApplianceTransport.cmd --diagnostics` from the checkout.
These checks require Python 3.11 and link their probes to the exact optimized
objects. Test helpers remain outside the runtime allowlist.

Software/loopback tests and live metadata-access fault injection are described in
[cpp-bridge.md](cpp-bridge.md). Installer compilation, payload inspection and an
isolated registration/removal smoke test can be performed without rebinding the
working adapter. Such a smoke test does not verify hardware preparation or actual
stock-driver restoration; those require a separate hardware installation test.

Runtime C++ targets define `NDEBUG` for release builds, so library assertion
messages cannot embed the local build directory. The packager rejects personal
profile paths or user SID literals in executable strings before copying them.
This privacy check does not replace runtime protocol/bounds validation.
