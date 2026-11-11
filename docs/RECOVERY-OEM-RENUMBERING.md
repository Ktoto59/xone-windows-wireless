# Recovery after Windows OEM INF renumbering

Windows can republish an unchanged adapter package under a different `oemN.inf`
and reuse the previous OEM number for an unrelated package. An old filename or
driver version is insufficient evidence for selecting a driver.

The recovery guard now requires the exact saved InstanceId, a present/OK device,
the model-specific service and normalized install section, the active INF SHA-256,
the recorded `BackupInfSHA256`, and the original exported package. It validates
the original Microsoft catalog signature and verifies each INF-declared payload
file against that specific catalog using Windows WinVerifyTrust. Missing, extra,
duplicate, linked, changed, or unverified files fail closed. Legacy metadata
without a recorded hash cannot be automatically renumbered.

The active published INF is resolved to its DriverStore package. All original
payload files, including CAT/SYS and firmware, must also match that package by
SHA-256. This matters because Microsoft has shipped different signed CAT/SYS
variants with identical INF bytes. The pinned downloadable CAB is not used as a
substitute for proving the original backup's integrity.

Windows API references: [explicit catalog member verification](https://learn.microsoft.com/en-us/windows/win32/api/wintrust/ns-wintrust-wintrust_catalog_info),
[published INF to DriverStore lookup](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupapi-setupgetinfdriverstorelocationw).
Catalog-member verification uses cached Windows trust information without URL
retrieval; the catalog must also pass `Get-AuthenticodeSignature`. Unavailable
trust evidence causes refusal. No certificate or trust-store settings change.

On proven stock renumbering, only `InfName` changes. A flushed temporary JSON is
published with `File.Replace(temp, state, uniqueArchive)`: replacement and the
byte-exact archive of the previous state are one operation. A recovery file lease,
expected-state comparison, and repeated package/device checks guard publication.
There is no delete/move-away gap and no non-atomic fallback. Registry snapshots,
idle policy, original DriverVersion, unknown fields, and original backup survive.
Retries produce no extra archive when the name is already current.

Setup validates existing recovery before stopping the bridge or preparing
dependencies. Bind reuses original snapshots and never exports over an existing
backup. Start/Stop validate both already-selected modes. Restore and uninstall
also verify an already-stock device. When Windows has removed the published
stock package, authorized Restore may stage the intact original backup without
`/install`; it selects a matching published package only after full payload
verification. Damaged backups never trigger substitution or driver switching.

## Check an existing installation

Use [Setup](INSTALL.md#upgrade-and-removal) for an in-place upgrade. If the RC.7
Preview is active, return to the installed runtime through the Preview manager
before running Setup.

Use the repair script from the release source to check an existing installation
without changing the driver binding. Run it under the Windows account that
owns the installation, using its actual folder.

```powershell
$Installed = Join-Path $env:LOCALAPPDATA 'Programs/xone-windows-wireless'
.\scripts\Repair-XoneRecovery.ps1 -Root $Installed
```

The result reports whether the current package was verified and the recorded
and verified OEM names. Use `-ApplyMetadata` to save a verified OEM name and
archive the previous state. The check and metadata update do not start or stop
the runtime, rebind or restart the adapter, or replace backup files. If
verification fails, keep the original recovery files and inspect the error.

## Regression verification

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tests/recovery_renumbering_tests.ps1 -PackageDirectory work/driver-catalog
pwsh.exe -NoProfile -ExecutionPolicy Bypass -File tests/recovery_renumbering_tests.ps1 -PackageDirectory work/driver-catalog
```

An optional `-SignedVariantDirectory <original-driver-backup>` additionally tests
the real signed variant and rejection of the wrong signed DriverStore variant.
All driver/registry/runtime operations in that suite are isolated mocks. It
exercises actual Switch control flow, failed Bind rollback, retry, Restore,
already-selected modes, Setup, and uninstall guards. It also covers exact archive
bytes, deep unknown fields, state/device races, sharing-denied writes, injected
archive failure, corrupt/missing/extra payload, and foreign device/driver identity.
CI runs the portable fixture against authenticated Microsoft CAB payloads.
