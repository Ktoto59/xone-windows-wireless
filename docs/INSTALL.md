# Install, upgrade and remove

Download [Setup for Windows 11 x64](https://github.com/Ktoto59/xone-windows-wireless/releases/download/v0.1.0/xone-windows-wireless-0.1.0-Setup-x64.exe)
or [build it from source](INSTALLER.md). Use Setup-x64.exe to register the
application and prepare the adapter. The runtime ZIP is for manual deployment.

**Do not update firmware through the bridge, including OTA headset updates.**
Stop the bridge and use a physical USB data cable for the actual device.
See [limitations and update instructions](LIMITATIONS.md).

## Requirements

- Windows 11 x64 and a logged-in user session.
- One Xbox Wireless Adapter, connected during setup: `045E:02FE` (tested),
  `045E:02E6`, `045E:02F9` or `045E:091E` (hardware validation pending).
  Setup installs the matching Microsoft stock package automatically if it is missing.
- Xbox Wireless Headset 2021 or 2024, or a supported Series controller.
- Administrator approval for adapter/dependency setup; internet access if verified
  firmware or the signed upstream USBip dependency is missing.

The application executables are unsigned. Kernel components are the system
WinUSB driver and signed upstream usbip-win2 0.9.8.1. TESTSIGNING and a change to
Secure Boot are not needed. The adapter is dedicated to this bridge while bound
to WinUSB; its stock wireless driver does not run alongside it.

## Installation and pairing

1. Connect the adapter and stop a development bridge running from another folder.
2. Run `xone-windows-wireless-0.1.0-Setup-x64.exe` as your normal Windows
   user. Approve the separate administrator prompt for setup.
3. Allow dependency preparation to finish. Setup downloads and installs missing
   Microsoft adapter drivers, verified RAM firmware and signed USBip automatically.
   You do not need to install Xbox Accessories, Python or Visual C++ separately. First-time USBip installation can
   briefly restart USB hubs. Restart Windows if requested. If Setup asks you to
   reconnect, unplug the adapter, plug it back into the same USB port, then
   choose **Start xone Wireless** from the Start menu.
4. Turn on your devices. For a device not already paired with this adapter,
   activate pairing on the device and briefly press the adapter's pairing button.
5. Choose the desired headset output/input in Windows or your application's audio
   settings. Connecting another headset does not change defaults automatically.

The bridge identifies supported models without a per-user MAC list. Eight
association slots are available; that is a software limit, not a promise that
eight simultaneous audio streams work. Two physical headset revisions and one
Series controller have been tested together on one PC. Both headsets are separate
audio devices; playing one application in both requires audio routing by the
application/Windows tools and is not automatic duplication by this bridge.

Setup remembers its independent start-now and sign-in startup selections on
upgrade. A required reboot or reconnect defers startup. The default is
**P3 + USB/IP low-latency** for supported headsets. A controller keeps the USBip
default. Existing explicit settings are preserved. See
[headset audio under CPU load](TROUBLESHOOTING.md#headset-audio-under-cpu-load)
for the compatibility setting and a way to check the active port.

The invisible C++ host runs in the installing user's session.
It does not run before sign-in. No Python, persistent PowerShell, control panel,
tray icon or overlay is installed. Firmware is loaded into adapter RAM, not
flashed as a persistent adapter update.

## Switch between the bridge and the Microsoft driver

Use the Start menu shortcuts, leaving the
adapter connected in its configured USB port. Close audio/input sessions and
switch the wireless device off before changing modes.

- **Stop xone Wireless** stops the owned bridge, removes its startup task and
  restores the saved Microsoft driver for this adapter. Your sign-in startup
  preference is retained, but the bridge stays off until you use Start again.
- **Start xone Wireless** selects WinUSB, restores sign-in startup if you had
  enabled it, and requests a start of the limited user-session bridge task.
  An opted-out sign-in preference remains off.

Changing drivers requests administrator approval. Approve with the same Windows
account that installed the application. Repeating a shortcut when its driver is
already selected does not request UAC or rebind the adapter. Errors and required
reconnect/restart steps appear in a dialog; a failed switch does not start the
bridge. If the headset does not reconnect after a successful change, turn it off,
unplug the adapter for 10 seconds, reconnect it, then turn the headset on.

The shortcuts require matching private recovery data and refuse another adapter,
account or installation's startup task. Keep `work/binding-state.json` and the
driver backup. Low-level `Setup-Action.ps1 -Action Start/Stop` still control only
the process for installer/maintenance use; `Set-XoneMode.ps1 -Mode Start/Stop`
performs the manual mode change.

If the saved OEM INF was renumbered, recovery validates the original signed
package and updates only the recorded OEM name. If the exact package is missing
from the Windows Driver Store, restoration stages the verified original backup.

## Upgrade and removal

1. Keep the adapter in its original USB port. Close active audio/input sessions.
   If RC.7 Preview is active, run `Restore-Stable` with the manager from that
   preview bundle and check that the Preview host has exited.
2. Keep a private copy of the installed `config` directory, `work/binding-state.json`
   and its original driver backup. Preserve any separate Preview pairing file
   if you paired additional devices while testing.
3. Compare the Setup SHA-256 with [the published checksums](https://github.com/Ktoto59/xone-windows-wireless/releases/download/v0.1.0/SHA256SUMS-0.1.0.txt).
   Run Setup as the
   same Windows user and use the existing installation directory. Upgrade in
   place. Setup stops its own host, keeps pairing and settings, and validates
   recovery data. An already valid WinUSB binding needs no rebind or restart.
   An existing installation in Microsoft driver mode stays in that mode until
   you choose **Start xone Wireless**, including when a start-now box is checked.
4. Review the startup selections. After setup, reconnect or restart only if
   requested. In bridge mode, check audio/input or query
   `scripts/Get-ControllerStatus.ps1 -Json` from the installation directory.

A recognized previous installation with an owned sign-in task can transfer
recovery data and pairing to another folder. Use the original directory for a
routine upgrade. If Setup reports missing ownership data, an active foreign
host or conflicting pairing, keep both folders and resolve the reported issue.

Keep the adapter in its original USB port and remove **xone Wireless** (or the
older **xone-windows-wireless** entry)
through Windows **Installed apps**. The uninstaller stops its host, unregisters
its sign-in task and restores the stock binding only if this installation owns
the recovery metadata. Reconnect the adapter afterwards. If restoration cannot
be verified, removal stops and preserves recovery files. Shared USBip and private
configuration/recovery data are retained. An existing WinUSB binding not created
or adopted by this installation is left as it was.

## Files and validation

Default directory: `%LOCALAPPDATA%\Programs\xone-windows-wireless`.
Private settings are under `config/*.local.json`. Adapter state and driver recovery
data remain under `work/`. Current native runtime status and counters use shared memory
and events, with no periodic state-file writes. Query the running installation with
`scripts/Get-ControllerStatus.ps1 -Json`. The release does not write application
logs or capture audio. The installer shows failures on screen. Keep `work/` and
`config/` private because they may contain addresses, instance IDs and local paths.

Hardware validation is limited to one development PC. Compilation and runtime tests do
not establish fresh-PC installation, hardware restoration on every PC, long-term
reliability or broad sleep/resume support. See [cpp-bridge.md](cpp-bridge.md) and
[TROUBLESHOOTING.md](TROUBLESHOOTING.md).
