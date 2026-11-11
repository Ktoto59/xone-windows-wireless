# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param(
    [ValidateSet('Plan','Bind','Restore')][string]$Mode = 'Plan',
    [string]$InstanceId = '',
    [string]$Root = (Split-Path -Parent $PSScriptRoot)
)
$ErrorActionPreference = 'Stop'
$taskRoot = [IO.Path]::GetFullPath($Root)
. (Join-Path $PSScriptRoot 'Device-Config.ps1')
. (Join-Path $PSScriptRoot 'Adapter-IdlePower.ps1')
. (Join-Path $PSScriptRoot 'Setup-Helpers.ps1')
$InstanceId=Resolve-XoneAdapterInstance $InstanceId
$taskPackage=Get-XoneAdapterPackage $InstanceId
$taskBinder = Join-Path $taskRoot 'outputs\xone-bind.exe'
$taskStatePath = Join-Path $taskRoot 'work\binding-state.json'
$taskRegPath = "HKLM:\SYSTEM\CurrentControlSet\Enum\$InstanceId"
$taskParamsPath = Join-Path $taskRegPath 'Device Parameters'
$taskGuid = '{215E9D83-9720-4A4C-8CF2-E8F40E366C21}'
if (-not (Test-Path -LiteralPath $taskBinder)) { throw 'Build outputs\xone-bind.exe first.' }

function Invoke-TaskBinder([string]$Action, [string]$Inf, [string]$Section) {
    $code=Invoke-XoneBindingHelper $taskBinder $Action $InstanceId $Inf $Section
    if ($code -eq 3010) {
        [void][IO.Directory]::CreateDirectory((Join-Path $taskRoot 'work'))
        @{Required=$true;Reason='Adapter binding change'} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $taskRoot 'work/setup-restart-required.json') -Encoding UTF8
        Write-Warning 'Windows requests a restart. Setup will report it without restarting automatically.'
    }
    elseif ($code -ne 0) { throw "Driver helper failed (exit $code)." }
}
function Read-TaskProperty([string]$Key) {
    (Get-PnpDeviceProperty -InstanceId $InstanceId -KeyName $Key -ErrorAction Stop).Data
}
function Save-TaskRegistryProperty([string]$Path,[string]$Name) {
    if (-not (Test-Path -LiteralPath $Path)) { return @{ Present=$false; Value=@() } }
    $taskProperties = Get-ItemProperty -LiteralPath $Path
    $taskProperty = $taskProperties.PSObject.Properties[$Name]
    if ($null -eq $taskProperty) { return @{ Present=$false; Value=@() } }
    return @{ Present=$true; Value=@($taskProperty.Value) }
}
function Restore-TaskRegistryProperty([string]$Path,[string]$Name,$Saved) {
    if ($Saved.Present) {
        if (-not (Test-Path -LiteralPath $Path)) { New-Item -Path $Path -Force | Out-Null }
        New-ItemProperty -LiteralPath $Path -Name $Name -Value ([string[]]$Saved.Value) -PropertyType MultiString -Force | Out-Null
    } elseif (Test-Path -LiteralPath $Path) {
        if ((Get-ItemProperty -LiteralPath $Path).PSObject.Properties[$Name]) {
            Remove-ItemProperty -LiteralPath $Path -Name $Name
        }
    }
}
function Restore-TaskRegistry($Saved) {
    Restore-TaskRegistryProperty $taskRegPath 'UpperFilters' $Saved.UpperFilters
    Restore-TaskRegistryProperty $taskParamsPath 'DeviceInterfaceGUIDs' $Saved.InterfaceGuids
    if($Saved.PSObject.Properties['IdlePower']){Restore-XoneIdlePower $taskParamsPath $Saved.IdlePower}
}
function Assert-TaskState($Saved) {
    if ($Saved.InstanceId -ne $InstanceId -or -not (Test-XoneStockBinding $Saved)) {
        throw 'Saved recovery state does not match the expected adapter and stock driver.'
    }
}

$taskDevice = Get-PnpDevice -InstanceId $InstanceId -PresentOnly -ErrorAction Stop
$taskService = Read-TaskProperty 'DEVPKEY_Device_Service'
$taskInf = Read-TaskProperty 'DEVPKEY_Device_DriverInfPath'
Write-Output "Adapter: $($taskDevice.FriendlyName); service=$taskService; INF=$taskInf"
$taskWindowsInf = Join-Path $env:windir 'INF'
$taskWinusbInf = Join-Path $taskWindowsInf 'winusb.inf'

if ($Mode -eq 'Plan') {
    Invoke-TaskBinder 'plan' $taskWinusbInf 'WINUSB'
    if ($taskService -eq $taskPackage.Service) {
        $taskSection = (Read-TaskProperty 'DEVPKEY_Device_DriverInfSection') -replace '(?i)\.NT.*$',''
        Invoke-TaskBinder 'plan' (Join-Path $taskWindowsInf $taskInf) $taskSection
    }
    Write-Output 'No device settings, registry values, or driver bindings changed.'
    return
}
Assert-XoneBindingAdministrator
[void][IO.Directory]::CreateDirectory((Join-Path $taskRoot 'work'))

$taskLease=[IO.FileStream]::new(($taskStatePath+'.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
try {
$taskCurrent=Get-XoneRecoveryDevice $InstanceId
$taskService=$taskCurrent.Service
$taskInf=$taskCurrent.InfName
if ($Mode -eq 'Restore') {
    if (-not [IO.File]::Exists($taskStatePath)) { throw 'No saved binding-state.json; keep the exported driver backup.' }
    $taskSaved=Sync-XoneRecoveryState $taskRoot $InstanceId -Update -Lease $taskLease
    $taskCurrent=Get-XoneRecoveryDevice $InstanceId
    Assert-XoneRecoveryDevice $taskCurrent $taskSaved (Assert-XoneRecoveryPackage $taskRoot $taskSaved)
    # An update may have restored the driver without restoring our registry
    # changes. Explicit Restore still reapplies the ORIGINAL registry snapshots.
    if($taskCurrent.Service -eq $taskSaved.Service){
        Restore-TaskRegistry $taskSaved
        Write-Output 'Stock binding verified and original registry settings restored.'
        return
    }
    $taskOriginal=Read-XoneRecoveryBytes $taskStatePath
    $taskRestore=Resolve-XoneRestoreDriver $taskRoot $taskSaved
    Invoke-TaskBinder 'plan' $taskRestore.Inf $taskSaved.Section
    $taskConfirmed=Get-XoneRecoveryDevice $InstanceId
    if(($taskConfirmed | ConvertTo-Json -Compress) -cne ($taskCurrent | ConvertTo-Json -Compress)){throw 'Adapter changed during Restore planning.'}
    $taskHash=Assert-XoneRecoveryPackage $taskRoot $taskSaved
    Assert-XoneRecoveryDevice $taskConfirmed $taskSaved $taskHash
    if((Get-FileHash -LiteralPath $taskRestore.Inf -Algorithm SHA256).Hash -ne $taskHash){throw 'Restore INF changed during planning.'}
    Assert-XonePublishedRecoveryPackage $taskRoot $taskSaved $taskRestore.Inf
    if($taskRestore.Repaired){Write-XoneRecoveryState $taskRoot $taskOriginal $taskRestore.State;$taskSaved=$taskRestore.State}
    Restore-TaskRegistry $taskSaved
    Invoke-TaskBinder 'install' $taskRestore.Inf $taskSaved.Section
    if((Read-TaskProperty 'DEVPKEY_Device_Service') -ne $taskSaved.Service){throw 'Stock binding verification failed; recovery data was preserved.'}
    Write-Output 'Stock binding restored. Unplug/replug the adapter, then run xone-probe xinput.'
    return
}
if ($taskService -ne $taskPackage.Service) { throw 'Bind requires the known Microsoft stock binding for this adapter model.' }
if([IO.File]::Exists($taskStatePath)){
    # Keep ORIGINAL filters, interface GUIDs, idle policy and all unknown fields.
    # Never re-export over the only original backup during a retry.
    $taskSaved=Sync-XoneRecoveryState $taskRoot $InstanceId -Update -Lease $taskLease
}else{
    $taskSection = (Read-TaskProperty 'DEVPKEY_Device_DriverInfSection') -replace '(?i)\.NT(?:amd64|x86|arm64)?(?:\..*)?$',''
    $taskSaved = [pscustomobject]@{
        InstanceId=$InstanceId; Service=$taskService; InfName=$taskInf; Section=$taskSection
        DriverVersion=(Read-TaskProperty 'DEVPKEY_Device_DriverVersion')
        BackupInfSHA256=(Get-FileHash -LiteralPath (Join-Path $taskWindowsInf $taskInf) -Algorithm SHA256).Hash.ToLowerInvariant()
        UpperFilters=(Save-TaskRegistryProperty $taskRegPath 'UpperFilters')
        InterfaceGuids=(Save-TaskRegistryProperty $taskParamsPath 'DeviceInterfaceGUIDs')
        IdlePower=(Save-XoneIdlePower $taskParamsPath)
    }
    Assert-TaskState $taskSaved
    $taskBackupRoot=Get-XoneRecoveryBackupRoot $taskRoot $taskSaved
    if([IO.Directory]::Exists($taskBackupRoot)){
        # A prior interrupted export is evidence, not scratch space.
        [void](Assert-XoneRecoveryPackage $taskRoot $taskSaved)
    }else{
        [void][IO.Directory]::CreateDirectory($taskBackupRoot)
        & (Get-XoneSystemTool 'pnputil.exe') /export-driver $taskInf $taskBackupRoot
        if ($LASTEXITCODE -ne 0) { throw 'Cannot export the stock driver; binding was not changed.' }
        [void](Assert-XoneRecoveryPackage $taskRoot $taskSaved)
    }
    Assert-XoneRecoveryDevice (Get-XoneRecoveryDevice $InstanceId) $taskSaved $taskSaved.BackupInfSHA256
    # CreateNew publication; no overwrite if another writer created a state.
    $taskTemporary=$taskStatePath+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
    try{
        Write-XoneJson $taskTemporary $taskSaved
        [IO.File]::Move($taskTemporary,$taskStatePath)
    }finally{if([IO.File]::Exists($taskTemporary)){[IO.File]::Delete($taskTemporary)}}
}
$taskCurrent=Get-XoneRecoveryDevice $InstanceId
Assert-XoneRecoveryDevice $taskCurrent $taskSaved (Assert-XoneRecoveryPackage $taskRoot $taskSaved)
if($taskCurrent.Service -ne $taskSaved.Service -or $taskCurrent.InfName -ne $taskSaved.InfName){throw 'Stock binding changed before Bind; switching refused.'}
Assert-XonePublishedRecoveryPackage $taskRoot $taskSaved (Get-XoneRecoveryInf $taskSaved)
Invoke-TaskBinder 'plan' $taskWinusbInf 'WINUSB'
$taskStockInf=Get-XoneRecoveryInf $taskSaved
Invoke-TaskBinder 'plan' $taskStockInf $taskSaved.Section
$taskStockHash=Assert-XoneRecoveryPackage $taskRoot $taskSaved
$taskCurrent=Get-XoneRecoveryDevice $InstanceId
Assert-XoneRecoveryDevice $taskCurrent $taskSaved $taskStockHash
if($taskCurrent.Service -ne $taskSaved.Service -or $taskCurrent.InfName -ne $taskSaved.InfName){throw 'Stock binding changed during Bind planning.'}
Assert-XonePublishedRecoveryPackage $taskRoot $taskSaved $taskStockInf

try {
    Enable-XoneIdlePower $taskParamsPath
    # Only this instance changes. Leave other device filters and other GUIDs intact.
    $taskFilters = @($taskSaved.UpperFilters.Value | Where-Object { $_ -ne 'xboxgip' })
    if ($taskFilters.Count) {
        New-ItemProperty -LiteralPath $taskRegPath -Name UpperFilters -Value ([string[]]$taskFilters) -PropertyType MultiString -Force | Out-Null
    } elseif ($taskSaved.UpperFilters.Present) {
        Remove-ItemProperty -LiteralPath $taskRegPath -Name UpperFilters
    }
    if (-not (Test-Path -LiteralPath $taskParamsPath)) { New-Item -Path $taskParamsPath -Force | Out-Null }
    $taskGuids = @($taskSaved.InterfaceGuids.Value) + @($taskGuid)
    New-ItemProperty -LiteralPath $taskParamsPath -Name DeviceInterfaceGUIDs -Value ([string[]]($taskGuids | Select-Object -Unique)) -PropertyType MultiString -Force | Out-Null
    Invoke-TaskBinder 'install' $taskWinusbInf 'WINUSB'
    if ((Read-TaskProperty 'DEVPKEY_Device_Service') -ne 'WinUSB') { throw 'Binding verification failed.' }
    Write-Output 'WinUSB binding selected. Unplug/replug the adapter before radio-test.'
    Write-Output 'Controllers/headsets will not function through the stock driver during this experiment.'
} catch {
    $taskOriginalError = $_
    Write-Warning 'Binding failed; attempting to restore the saved registry and stock driver.'
    try {
        [void](Assert-XoneRecoveryPackage $taskRoot $taskSaved)
        if((Get-FileHash -LiteralPath $taskStockInf -Algorithm SHA256).Hash -ne $taskStockHash){throw 'Rollback INF changed; automatic binding refused.'}
        Assert-XonePublishedRecoveryPackage $taskRoot $taskSaved $taskStockInf
        Restore-TaskRegistry $taskSaved
        Invoke-TaskBinder 'install' $taskStockInf $taskSaved.Section
    } catch { Write-Warning "Automatic restoration failed: $_. Use Device Manager and work\driver-backup." }
    throw $taskOriginalError
}

}finally{$taskLease.Dispose()}
