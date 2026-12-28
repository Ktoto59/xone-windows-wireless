# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param([ValidateSet('P3','P6')][string]$Profile,
      [string]$Root,
      [ValidateSet('low-latency','zero-copy')][string]$HeadsetReceiveMode)
$ErrorActionPreference='Stop'
if(-not $PSBoundParameters.ContainsKey('Root')){$Root=Split-Path -Parent $PSScriptRoot}
if(-not $Profile -and -not $HeadsetReceiveMode){throw 'Specify -Profile, -HeadsetReceiveMode or both.'}
. (Join-Path $PSScriptRoot 'Setup-Helpers.ps1')
$path=Join-Path $Root 'config/devices.local.json'
$config=Read-XoneJson $path
if(-not $config -or $config.Version -ne 1){throw 'A version 1 devices.local.json is required.'}
if($Profile){$config | Add-Member -NotePropertyName AudioProfile -NotePropertyValue $Profile.ToUpperInvariant() -Force}
if($HeadsetReceiveMode){
    $config | Add-Member -NotePropertyName HeadsetUsbipReceiveMode -NotePropertyValue $HeadsetReceiveMode.ToLowerInvariant() -Force
}
Write-XoneJson $path $config -Depth 100
Write-Output 'Settings saved for the next host start. The running session has not changed.'
if($Profile){Write-Output 'An explicit XONE_AUDIO_PROFILE in the host environment takes precedence over AudioProfile.'}
