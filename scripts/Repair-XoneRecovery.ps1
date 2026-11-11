# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param([string]$Root=(Split-Path -Parent $PSScriptRoot),[switch]$ApplyMetadata)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'Setup-Helpers.ps1')
$Root=[IO.Path]::GetFullPath($Root)
$config=Read-XoneJson (Join-Path $Root 'config/devices.local.json')
if(-not $config.AdapterInstanceId){throw 'The installed adapter configuration is required.'}
$before=Read-XoneJson (Join-Path $Root 'work/binding-state.json')
if(-not $before){throw 'Readable original recovery metadata is required.'}
$result=Sync-XoneRecoveryState $Root $config.AdapterInstanceId -Update:$ApplyMetadata
[pscustomobject]@{Verified=$true;PreviousInf=$before.InfName;VerifiedInf=$result.InfName;MetadataApplied=[bool]$ApplyMetadata;BindingChanged=$false}
