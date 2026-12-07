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
A Windows-requested reboot is reported by Setup; the registered host starts at
sign-in after reboot, without requiring manual dependency commands.

Setup runs adapter/dependency preparation with UAC, then applies two independent
startup choices: **Start automatically when I sign in to Windows** and **Start
xone Wireless after installation**. Both default to enabled on a fresh install;
upgrades remember the previous selections. A requested Windows reboot skips
start-now: after restart, the selected sign-in task can start the bridge, or the
user can start it from the Start menu when autostart is off. Autostart is a limited
interactive-user
Task Scheduler entry targeting the C++ host, with no stored password. Registering
that entry does not itself launch the bridge. Start-now without autostart creates
an on-demand task without a sign-in trigger.

Before replacing files, RC.8 checks for active runtimes in all Windows sessions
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

Use Windows x64, Visual Studio C++ Build Tools, a Windows SDK and Inno Setup:

```powershell
.\scripts\Build-Installer.ps1 -IsccPath 'C:\path\to\ISCC.exe'
```

The default builder uses `Build-Appliance.cmd --release outputs\appliance-release`
with P3 for RC.8.3 Preview. The release runtime disables lifecycle and anomaly journals, health
files, AudioTrace and verbose packet tracing at compile time. Live status and
operational counters use shared memory. Maintenance results and recovery
backups remain local.
`-EnableDiagnostics` selects a development build, with explicit profile and
trace settings. `Build-Appliance.cmd --no-diagnostics` disables journals as well.
The appliance builder also builds the binding helper into that same directory.
All three runtime EXEs and Setup embed the shared [application icon](../assets/branding/README.md).
`-SkipBuild -LauncherDir <directory>` packages
explicit, already tested binaries. Use a fresh version/staging directory; the
builder refuses to overwrite an existing package stage.

Artifacts in `dist/` are Setup EXE, minimal runtime ZIP and corresponding source
ZIP. Run the packager from a clean Git checkout of the release commit. The
runtime uses an explicit allowlist. Each ZIP contains a manifest with the commit
and SHA-256 for its files. Distribute the corresponding source ZIP with the GPL
runtime. The public packages exclude Microsoft driver and firmware binaries.

## Validation boundaries

Software/loopback tests and live metadata-access fault injection are described in
[cpp-bridge.md](cpp-bridge.md). Installer compilation, payload inspection and an
isolated registration/removal smoke test can be performed without rebinding the
working adapter. Such a smoke test does not verify hardware preparation or actual
stock-driver restoration; those require a separate hardware installation test.

Runtime C++ targets define `NDEBUG` for release builds, so library assertion
messages cannot embed the local build directory. The packager rejects personal
profile paths or user SID literals in executable strings before copying them.
This privacy check does not replace runtime protocol/bounds validation.
