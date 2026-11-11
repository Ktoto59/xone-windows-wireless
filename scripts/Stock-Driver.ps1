# SPDX-License-Identifier: GPL-2.0-or-later
# Verified model packages only. Dot-sourcing performs no IO or driver changes.
function Get-XoneBundledStockCab([string]$Root,[string]$InstanceId){
    $package=Get-XoneAdapterPackage $InstanceId
    $cab=Join-Path $Root ('drivers/stock/'+$package.Model+'.cab')
    if(-not [IO.File]::Exists($cab)){return $null}
    if((Get-Item -LiteralPath $cab -Force).LinkType -in @('SymbolicLink','Junction') -or
       (Get-Item -LiteralPath (Split-Path -Parent $cab) -Force).LinkType -in @('SymbolicLink','Junction')){throw 'Linked stock-driver payload refused.'}
    if((Get-FileHash -LiteralPath $cab -Algorithm SHA256).Hash.ToLowerInvariant() -ne $package.Hash){throw 'Bundled stock-driver checksum mismatch. Reinstall the application.'}
    return $cab
}
function Get-XonePreparedStockPackage([string]$Root,[string]$InstanceId,[switch]$AllowDownload){
    $package=Get-XoneAdapterPackage $InstanceId
    $cab=Get-XoneBundledStockCab $Root $InstanceId
    if(-not $cab){
        if(-not $AllowDownload){throw 'The optional offline stock-driver package is missing. Setup can download the verified package when preparing a fresh installation.'}
        $cabName=if($package.Model -eq '02FE'){'adapter-driver.cab'}else{'adapter-'+$package.Model+'.cab'}
        $cab=Join-Path $Root ('work/downloads/'+$cabName)
        Get-XoneDownload $package.Url $cab $package.Hash
    }
    $directory=Join-Path $Root ('work/downloads/stock-'+$package.Model+'-'+$package.Hash)
    [void][IO.Directory]::CreateDirectory($directory)
    & (Get-XoneSystemTool 'expand.exe') '-F:*' $cab $directory | Out-Host
    if($LASTEXITCODE -ne 0){throw 'Cannot extract the verified Microsoft stock-driver package.'}
    $catalog=Join-Path $directory $package.Catalog
    $signature=Get-AuthenticodeSignature -LiteralPath $catalog
    if($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'CN=Microsoft Windows Hardware Compatibility Publisher,'){throw 'Microsoft stock-driver catalog verification failed.'}
    $inf=Join-Path $directory $package.Inf
    if(-not [IO.File]::ReadAllText($inf).Contains(('USB\VID_045E&PID_'+$package.Model))){throw 'Stock-driver hardware ID mismatch.'}
    return [pscustomobject]@{Inf=$inf;Directory=$directory;Package=$package}
}
function Get-XonePublishedStockInf([string]$Hash,[string]$Root='',$Saved=$null){
    $directory=Join-Path $env:windir 'INF'
    foreach($file in Get-ChildItem -LiteralPath $directory -File -Filter 'oem*.inf'){
        if((Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant() -eq $Hash){
            if($Root){try{Assert-XonePublishedRecoveryPackage $Root $Saved $file.FullName}catch{continue}}
            return $file.FullName
        }
    }
    throw 'Windows did not publish the verified stock-driver INF.'
}
function Resolve-XoneRestoreDriver([string]$Root,$Saved){
    $hash=Assert-XoneRecoveryPackage $Root $Saved
    $device=Get-XoneRecoveryDevice $Saved.InstanceId
    Assert-XoneRecoveryDevice $device $Saved $hash
    $inf=Get-XoneRecoveryInf $Saved
    if([IO.File]::Exists($inf) -and (Get-FileHash -LiteralPath $inf -Algorithm SHA256).Hash -eq $hash){
        try{
            Assert-XonePublishedRecoveryPackage $Root $Saved $inf
            return [pscustomobject]@{Inf=$inf;State=$Saved;Repaired=$false}
        }catch{} # Identical INF may belong to a different signed CAT/SYS variant.
    }
    # A stale OEM number may now belong to an entirely unrelated package.
    # Locate only a byte-identical published INF before considering staging.
    $published=$null
    try{$published=Get-XonePublishedStockInf $hash $Root $Saved}catch{}
    if($published){
        Assert-XonePublishedRecoveryPackage $Root $Saved $published
        $state=$Saved | ConvertTo-Json -Depth 100 | ConvertFrom-Json
        $state.InfName=[IO.Path]::GetFileName($published)
        return [pscustomobject]@{Inf=$published;State=$state;Repaired=$true}
    }
    # The original package is intact but may no longer be published. Stage
    # that exact verified backup, without /install or substituting another CAB.
    $backup=Get-XoneRecoveryBackupRoot $Root $Saved
    $original=@(Get-ChildItem -LiteralPath $backup -Recurse -File -Filter (Get-XoneAdapterPackage $Saved.InstanceId).Inf)
    if($original.Count -ne 1){throw 'Original recovery INF is ambiguous.'}
    $code=Invoke-XonePnputil @('/add-driver',$original[0].FullName)
    if($code -notin @(0,3010)){throw ('Cannot stage the original stock driver (code '+$code+').')}
    if($code -eq 3010){Write-XoneJson (Join-Path $Root 'work/setup-restart-required.json') @{Required=$true;Reason='Stock driver staging'}}
    $published=Get-XonePublishedStockInf $hash $Root $Saved
    Assert-XonePublishedRecoveryPackage $Root $Saved $published
    $state=$Saved | ConvertTo-Json -Depth 100 | ConvertFrom-Json
    $state.InfName=[IO.Path]::GetFileName($published)
    $state | Add-Member -NotePropertyName RecoveryPackageSource -NotePropertyValue 'OriginalBackup' -Force
    # The original verified backup is retained, including legacy flat layouts.
    return [pscustomobject]@{Inf=$published;State=$state;Repaired=$true}
}
