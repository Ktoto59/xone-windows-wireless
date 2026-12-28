; SPDX-License-Identifier: GPL-2.0-or-later
#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef BuildSuffix
  #define BuildSuffix ""
#endif
#ifndef StageDir
  #error StageDir must point to a verified public release stage
#endif
[Setup]
#ifdef InstallerSmokeTest
AppId={{40E8C37A-1A80-41D6-A4BB-0578AD2B7A19}
AppName=xone-windows-wireless installer smoke test
SetupMutex=xone-windows-wireless-installer-smoke
DefaultDirName={localappdata}\Programs\xone-windows-wireless-smoke
DefaultGroupName=xone-windows-wireless-smoke
OutputBaseFilename=xone-installer-smoke
#else
AppId={{40E8C37A-1A80-41D6-A4BB-0578AD2B7A18}
AppName=xone Wireless
SetupMutex=Global\xone-windows-wireless-installer
DefaultDirName={localappdata}\Programs\xone-windows-wireless
DefaultGroupName=xone-windows-wireless
OutputBaseFilename=xone-windows-wireless-{#AppVersion}{#BuildSuffix}-Setup-x64
#endif
AppVersion={#AppVersion}
VersionInfoVersion=0.1.0.1000
VersionInfoTextVersion={#AppVersion}
VersionInfoProductVersion=0.1.0.1000
VersionInfoProductTextVersion={#AppVersion}
AppVerName=xone Wireless {#AppVersion}
AppPublisher=Ktoto59
AppPublisherURL=https://github.com/Ktoto59/xone-windows-wireless
AppSupportURL=https://github.com/Ktoto59/xone-windows-wireless/issues
AppUpdatesURL=https://github.com/Ktoto59/xone-windows-wireless/releases
PrivilegesRequired=lowest
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.22000
DisableProgramGroupPage=yes
DisableWelcomePage=yes
DisableDirPage=yes
DisableReadyPage=no
OutputDir=..\dist
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\assets\branding\app.ico
UninstallDisplayIcon={app}\outputs\xone-background.exe
CloseApplications=no
RestartApplications=no
SetupLogging=no
UsePreviousTasks=yes

[Messages]
WizardSelectTasks=Start xone Wireless
SelectTasksDesc=Choose when the bridge should run.
SelectTasksLabel2=Connect one Xbox Wireless Adapter and keep it plugged in. Setup prepares the drivers and headset audio automatically.
ReadyLabel1=Check your choices before starting adapter setup.

[Tasks]
Name: "autostart"; Description: "Start when I sign in to Windows"
Name: "startnow"; Description: "Start as soon as setup is complete"

[Files]
#ifdef InstallerSmokeTest
Source: "{#SmokePreflightScript}"; DestName: "Setup-Action.ps1"; Flags: dontcopy
#else
Source: "{#StageDir}\scripts\Setup-Action.ps1"; Flags: dontcopy
Source: "{#StageDir}\scripts\Setup-Helpers.ps1"; Flags: dontcopy
Source: "{#StageDir}\scripts\Setup-Lifecycle.ps1"; Flags: dontcopy
Source: "{#StageDir}\scripts\Device-Config.ps1"; Flags: dontcopy
Source: "{#StageDir}\scripts\Stock-Driver.ps1"; Flags: dontcopy
Source: "{#StageDir}\scripts\Recovery-State.ps1"; Flags: dontcopy
Source: "{#StageDir}\scripts\Recovery-Catalog.cs"; Flags: dontcopy
Source: "{#StageDir}\outputs\xone-background.exe"; Flags: dontcopy
#endif
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Start xone Wireless"; Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File ""{app}\scripts\Set-XoneMode.ps1"" -Mode Start"; WorkingDir: "{app}"; IconFilename: "{app}\outputs\xone-background.exe"; Comment: "Select WinUSB and start the bridge; driver changes require administrator approval"
Name: "{group}\Stop xone Wireless"; Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File ""{app}\scripts\Set-XoneMode.ps1"" -Mode Stop"; WorkingDir: "{app}"; IconFilename: "{app}\outputs\xone-background.exe"; Comment: "Stop the bridge and restore the Microsoft driver; driver changes require administrator approval"
Name: "{group}\Uninstall xone-windows-wireless"; Filename: "{uninstallexe}"; IconFilename: "{app}\outputs\xone-background.exe"; IconIndex: 0

[Code]
var
  SetupGate: THandle;
  PreflightExtracted: Boolean;
  AdapterOutcome: String;

#ifndef InstallerSmokeTest
function CreateSetupMutex(Attributes: LongWord; InitialOwner: Boolean; Name: String): THandle;
  external 'CreateMutexW@kernel32.dll stdcall setuponly';
function CloseSetupMutex(Handle: THandle): Boolean;
  external 'CloseHandle@kernel32.dll stdcall setuponly';
#endif

procedure ReleaseSetupGate();
begin
#ifndef InstallerSmokeTest
  if SetupGate <> 0 then CloseSetupMutex(SetupGate);
  SetupGate := 0;
#endif
end;

procedure DeinitializeSetup();
begin
  ReleaseSetupGate();
end;

function NeedRestart(): Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\work\setup-restart-required.json'));
end;
function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo,
  MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
var
  OnLogin, StartNow: String;
begin
  if WizardIsTaskSelected('autostart') then OnLogin := 'On' else OnLogin := 'Off';
  if WizardIsTaskSelected('startnow') then StartNow := 'Yes' else StartNow := 'No';
  Result := 'Start at sign-in: ' + OnLogin + NewLine + 'Start after setup: ' + StartNow + NewLine +
    'Headset defaults: P3 + low-latency. Saved overrides are kept.' + NewLine + NewLine +
    'Approve adapter setup when Windows asks. First-time USBip setup can briefly restart USB hubs.' + NewLine + NewLine +
    'Start uses WinUSB. Stop restores the Microsoft driver. An upgrade keeps a stopped adapter in Microsoft mode.' + NewLine + NewLine +
    'For firmware updates, stop the bridge and connect the device with a USB data cable.';
end;
function StartupChoice: String;
begin
  if WizardIsTaskSelected('autostart') then Result := 'on' else Result := 'off';
end;
function MaintenanceResultPath(Action: String): String;
begin
#ifdef InstallerSmokeTest
  Result := ExpandConstant('{app}\work\setup-') + Action + '.json';
#else
  { Inno removes the temporary replies when Setup or Uninstall exits. }
  Result := ExpandConstant('{tmp}\setup-') + Action + '.json';
#endif
end;

function ReadAdapterOutcome(): String;
var
  Lines: TArrayOfString;
  StatePath: String;
begin
  StatePath := MaintenanceResultPath('ConfigureStartup') + '.state.txt';
  Result := '';
#ifdef InstallerSmokeTest
  if not FileExists(StatePath) then begin
    Result := 'ready';
    Exit;
  end;
#endif
  if LoadStringsFromFile(StatePath, Lines) then
    if GetArrayLength(Lines) = 1 then Result := Trim(Lines[0]);
  if (Result <> 'ready') and (Result <> 'stock') and (Result <> 'reconnect') then
    RaiseException('Could not verify the adapter state. Keep the adapter connected and retry Setup.');
end;

function MaintenanceFailure(Action, Message: String; ResultCode: Integer): String;
var
  Lines: TArrayOfString;
  I: Integer;
begin
  Result := Message + #13#10 + 'Exit code: ' + IntToStr(ResultCode);
  if LoadStringsFromFile(MaintenanceResultPath(Action) + '.error.txt', Lines) then begin
    for I := 0 to GetArrayLength(Lines) - 1 do begin
      if I >= 8 then Break;
      Result := Result + #13#10 + Copy(Lines[I], 1, 350);
    end;
  end;
  Result := Result + #13#10 + #13#10 + 'Keep the adapter connected. Correct the issue above and retry Setup.';
end;

function RunMaintenance(Action: String; Elevated: Boolean; var ResultCode: Integer): Boolean;
var
  ProgramPath, Parameters: String;
begin
#ifdef InstallerSmokeTest
  { Separate compiled test product: never executes setup/driver/startup hooks. }
  if Action = 'InitializePreferences' then begin
    RegWriteStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{40E8C37A-1A80-41D6-A4BB-0578AD2B7A19}_is1', 'SmokeStartup', StartupChoice);
    RegWriteDWordValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{40E8C37A-1A80-41D6-A4BB-0578AD2B7A19}_is1', 'SmokeStartRequested', 0);
  end;
  if Action = 'Start' then
    RegWriteDWordValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{40E8C37A-1A80-41D6-A4BB-0578AD2B7A19}_is1', 'SmokeStartRequested', 1);
  ResultCode := 0;
  Result := True;
  Exit;
#endif
  ResultCode := 0;
  ProgramPath := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
  DeleteFile(MaintenanceResultPath(Action) + '.error.txt');
  if Action = 'ConfigureStartup' then DeleteFile(MaintenanceResultPath(Action) + '.state.txt');
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' + ExpandConstant('{app}\scripts\Setup-Action.ps1') + '" -Action ' + Action + ' -ResultPath "' + MaintenanceResultPath(Action) + '"';
  if Action = 'InitializePreferences' then Parameters := Parameters + ' -Startup ' + StartupChoice;
  if Action = 'Start' then Parameters := Parameters + ' -AfterSetup';
  if Elevated then
    Result := ShellExec('runas', ProgramPath, Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode)
  else
    Result := Exec(ProgramPath, Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
end;
procedure ApplyMaintenance(Action, Status, Failure: String; Elevated: Boolean);
var
  ResultCode: Integer;
begin
  WizardForm.StatusLabel.Caption := Status;
  WizardForm.FilenameLabel.Caption := '';
  if not RunMaintenance(Action, Elevated, ResultCode) then begin
    if Elevated then
      RaiseException(Failure + #13#10 + 'Windows approval may have been cancelled. Run Setup again to retry.')
    else RaiseException(MaintenanceFailure(Action, Failure, ResultCode));
  end;
  if ResultCode <> 0 then RaiseException(MaintenanceFailure(Action, Failure, ResultCode));
end;

function RunPreflight(Action: String): String;
var
  ProgramPath, Parameters, ResultPath: String;
  ResultCode, I: Integer;
  Lines: TArrayOfString;
begin
  Result := '';
  if not PreflightExtracted then begin
    ExtractTemporaryFile('Setup-Action.ps1');
#ifndef InstallerSmokeTest
    ExtractTemporaryFile('Setup-Helpers.ps1');
    ExtractTemporaryFile('Setup-Lifecycle.ps1');
    ExtractTemporaryFile('Device-Config.ps1');
    ExtractTemporaryFile('Stock-Driver.ps1');
    ExtractTemporaryFile('Recovery-State.ps1');
    ExtractTemporaryFile('Recovery-Catalog.cs');
    ExtractTemporaryFile('xone-background.exe');
#endif
    PreflightExtracted := True;
  end;
  ResultPath := ExpandConstant('{tmp}\setup-') + Action + '.json';
  DeleteFile(ResultPath + '.error.txt');
  ProgramPath := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' +
    ExpandConstant('{tmp}\Setup-Action.ps1') + '" -Action ' + Action +
    ' -InstallationRoot "' + ExpandConstant('{app}') + '" -ResultPath "' + ResultPath + '"';
  if not Exec(ProgramPath, Parameters, ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    Result := 'Could not start the Setup preflight. Retry Setup. Windows error: ' + IntToStr(ResultCode)
  else if ResultCode <> 0 then
    Result := 'Setup preflight failed. Close the conflicting runtime or correct the reported error, then retry.' + #13#10 +
      'Exit code: ' + IntToStr(ResultCode);
  if Result <> '' then begin
    if LoadStringsFromFile(ResultPath + '.error.txt', Lines) then
      for I := 0 to GetArrayLength(Lines) - 1 do
        Result := Result + #13#10 + Lines[I];
#ifdef InstallerSmokeTest
    Log(Result);
#endif
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ErrorMessage: String;
begin
  if (CurStep = ssInstall) or (CurStep = ssPostInstall) then begin
    ErrorMessage := RunPreflight('PreflightCheck');
    if ErrorMessage <> '' then RaiseException(ErrorMessage);
  end;
  if CurStep = ssPostInstall then begin
    ApplyMaintenance('InitializePreferences', 'Saving installation preferences...', 'Could not save installation preferences.', False);
    ApplyMaintenance('AutomaticSetup', 'Preparing adapter and Windows components...', 'Adapter setup did not complete.', True);
    ApplyMaintenance('ConfigureStartup', 'Applying Windows sign-in settings...', 'Could not apply startup settings.', False);
    AdapterOutcome := ReadAdapterOutcome();
    ReleaseSetupGate();
    if WizardIsTaskSelected('startnow') and (AdapterOutcome = 'ready') and not NeedRestart then
      ApplyMaintenance('Start', 'Starting xone Wireless...', 'Could not start the bridge.', False);
  end;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpFinished then begin
    if NeedRestart then begin
      if (AdapterOutcome = 'stock') or not WizardIsTaskSelected('autostart') then
        WizardForm.FinishedLabel.Caption := 'Restart Windows. Then choose Start xone Wireless in the Start menu when you want to use the bridge.'
      else
        WizardForm.FinishedLabel.Caption := 'Restart Windows to complete adapter setup. The bridge will start when you sign in.';
    end else if AdapterOutcome = 'stock' then
      WizardForm.FinishedLabel.Caption := 'The Microsoft driver is still active. Choose Start xone Wireless in the Start menu to switch to the bridge.'
    else if AdapterOutcome = 'reconnect' then
      WizardForm.FinishedLabel.Caption := 'Unplug the adapter, plug it back into the same USB port, then choose Start xone Wireless in the Start menu.'
    else if not WizardIsTaskSelected('startnow') then
      WizardForm.FinishedLabel.Caption := 'Setup is complete. Choose Start xone Wireless in the Start menu when you are ready.'
    else
      WizardForm.FinishedLabel.Caption := 'Turn on your device. If it is new, pair it with the adapter. For headset audio, select the headset in Windows Sound settings.';
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
#ifndef InstallerSmokeTest
  if SetupGate = 0 then begin
    SetupGate := CreateSetupMutex(0, False, 'Global\xone-windows-wireless-setup');
    if (SetupGate = 0) or (DLLGetLastError = 183) then begin
      ReleaseSetupGate();
      Result := 'Could not reserve the xone runtime for Setup. Close other xone installers and retry.';
      Exit;
    end;
  end;
#endif
  try
    Result := RunPreflight('Preflight');
  except
    Result := 'Could not prepare the Setup preflight. ' + GetExceptionMessage;
  end;
  if Result <> '' then ReleaseSetupGate();
end;

function InitializeUninstall(): Boolean;
var
  ResultCode: Integer;
begin
  Result := RunMaintenance('Remove', FileExists(ExpandConstant('{app}\work\binding-state.json')), ResultCode);
  if Result then Result := ResultCode = 0;
  if not Result then
    MsgBox('Uninstall was stopped because the bridge or stock-driver restoration could not be verified. Connect the adapter to its original USB port and retry. Your files and recovery backup have been kept.', mbError, MB_OK)
  else if not UninstallSilent then
    MsgBox('The bridge is stopped and any stock binding owned by this installation is restored. Reconnect the adapter. Private work/config files and shared USBip are kept; remove them separately only when no longer needed.', mbInformation, MB_OK);
end;
