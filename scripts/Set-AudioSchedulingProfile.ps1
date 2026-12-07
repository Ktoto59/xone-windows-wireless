# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param([Parameter(Mandatory)][ValidateSet('P3','P6')][string]$Profile,
      [string]$Root=(Split-Path -Parent $PSScriptRoot))
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'Setup-Helpers.ps1')
$path=Join-Path $Root 'config/devices.local.json'
$config=Read-XoneJson $path
if(-not $config -or $config.Version -ne 1){throw 'A version 1 devices.local.json is required.'}
$config | Add-Member -NotePropertyName AudioProfile -NotePropertyValue $Profile.ToUpperInvariant() -Force
Write-XoneJson $path $config -Depth 100
Write-Output 'Profile saved for the next host start. An explicit XONE_AUDIO_PROFILE in the host environment takes precedence.'
