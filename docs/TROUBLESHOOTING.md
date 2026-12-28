# Troubleshooting xone Wireless

## Headset audio under CPU load

Check the installed version, selected scheduler and USB/IP receive mode from
a normal Windows PowerShell window. Run these commands while the headset is on.

```powershell
Set-Location "$env:LOCALAPPDATA\Programs\xone-windows-wireless"
$audio = .\scripts\Get-AudioSchedulingStatus.ps1 | ConvertFrom-Json
$audio.RuntimeVersion
$audio.Profile
$audio.RequestedHeadsetReceiveMode
& "$env:ProgramW6432\USBip\usbip.exe" port
```

For v0.1.0 the defaults are `P3` and `low-latency`. Compare the host request
with the `mode` line for the imported headset port. A controller can still use
`zero-copy`. The release returns `Unavailable` for *extended* counters even
when audio is working. The profile and requested mode are still shown.
Keep the raw USB port listing private.

If an upgrade kept a previous override, restore both defaults with

```powershell
.\scripts\Set-AudioSchedulingProfile.ps1 -Profile P3 -HeadsetReceiveMode low-latency
```

To compare with the earlier USB/IP behavior while keeping your scheduler, use

```powershell
.\scripts\Set-AudioSchedulingProfile.ps1 -HeadsetReceiveMode zero-copy
```

Both changes take effect at the **next host start**. With the bridge active,
close audio and game sessions first. To restart the host without changing the
driver or sign-in settings, run these two commands from the installation folder.

```powershell
.\scripts\Set-AutomaticBridge.ps1 -Mode Stop
.\scripts\Set-AutomaticBridge.ps1 -Mode Start
```

The **Stop xone Wireless** Start menu shortcut also switches the adapter back to
the Microsoft driver. Use it if you want to leave bridge mode. An explicit
`XONE_AUDIO_PROFILE` inherited by the host takes precedence over `AudioProfile`.
Avoid changing global CPU priorities or running a second USBip attach command.

## Installation and connection

- **Setup fails.** Note the stage and error shown in the wizard before closing it.
  Check that one adapter is connected in its original port. Retry as the same
  Windows user, with internet access for any missing prerequisites.
- **Setup asks to reconnect the adapter.** Plug it back into the same USB
  port and choose **Start xone Wireless**. If Windows requests a reboot,
  restart Windows first.
- **Setup reports another host or radio.** Close the test build using its own
  stop control and retry. The wizard refuses to stop an unverified process.
- **An upgrade finished but the bridge is stopped.** If the adapter was using
  Microsoft's driver, the installer keeps it in that mode until you choose
  **Start xone Wireless**. Also check your start-now and sign-in choices.
- **A device is missing.** Turn it on, then query the running installation with
  `.\scripts\Get-ControllerStatus.ps1`. Use both pairing buttons only if the
  saved association does not return.
- **One headset is silent.** Choose its playback endpoint explicitly in Windows
  or in the application. Each headset has its own endpoint.
- **Uninstall stops.** Reconnect the adapter to its original USB port and retry.
  Keep `work/binding-state.json` and the original driver backup until restoration succeeds.

## Reporting a problem

Include the app version, Windows build, model, approximate time, workload,
applied profile and receive mode. Mention if the device disappeared from
Windows or only the sound was interrupted. Remove identifiers and private paths
from any error you share.

The release keeps live state in RAM and does not write application logs. The
Diagnostic build adds RAM timing counters. Packet capture, disk journals and
crash tracing belong to development builds. Do not upload your raw `work` or
`config` directories. See [privacy](PRIVACY.md) and [limitations](LIMITATIONS.md).

Windows error 31 on a bulk read indicates a WinUSB pipe failure. The code alone
cannot distinguish the device, adapter, USB controller or power transition.
An ordinary read timeout (121) is nonfatal.
