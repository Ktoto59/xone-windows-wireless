@echo off
setlocal
pushd "%~dp0.."
set "XONE_APPLIANCE_MODE=%~1"
if not defined XONE_APPLIANCE_MODE set "XONE_APPLIANCE_MODE=--release"
set "XONE_APPLIANCE_PROFILE=release"
set "XONE_APPLIANCE_TELEMETRY=false"
set "XONE_APPLIANCE_TRACES=false"
set "XONE_APPLIANCE_DEFAULT=P3"
set "XONE_APPLIANCE_DIAGNOSTICS=/DXONE_DISABLE_DIAGNOSTICS"
set "XONE_APPLIANCE_RELEASE=/DXONE_DEFAULT_AUDIO_PROFILE_P3 /DXONE_DISABLE_AUDIO_TRACE /DXONE_DISABLE_VERBOSE_TRACE"
if /i "%XONE_APPLIANCE_MODE%"=="--diagnostics" (
    set "XONE_APPLIANCE_PROFILE=diagnostic"
    set "XONE_APPLIANCE_TELEMETRY=true"
    set "XONE_APPLIANCE_DIAGNOSTICS=/DXONE_DISABLE_DIAGNOSTICS /DXONE_ENABLE_AUDIO_TELEMETRY=1"
) else if /i "%XONE_APPLIANCE_MODE%"=="--development" (
    set "XONE_APPLIANCE_PROFILE=candidate"
    set "XONE_APPLIANCE_TELEMETRY=true"
    set "XONE_APPLIANCE_TRACES=true"
    set "XONE_APPLIANCE_DEFAULT=Legacy"
    set "XONE_APPLIANCE_DIAGNOSTICS=/DXONE_ENABLE_AUDIO_TELEMETRY=1"
    set "XONE_APPLIANCE_RELEASE="
) else if /i not "%XONE_APPLIANCE_MODE%"=="--release" if /i not "%XONE_APPLIANCE_MODE%"=="--no-diagnostics" exit /b 2
set "XONE_APPLIANCE_BUILD=build\appliance-%XONE_APPLIANCE_PROFILE%"
set "XONE_APPLIANCE_OUTPUT=outputs\appliance-%XONE_APPLIANCE_PROFILE%"
if not "%~2"=="" set "XONE_APPLIANCE_OUTPUT=%~2"
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "XONE_APPLIANCE_VS=%%i"
if not defined XONE_APPLIANCE_VS exit /b 1
call "%XONE_APPLIANCE_VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 exit /b 1
if not exist %XONE_APPLIANCE_BUILD% mkdir %XONE_APPLIANCE_BUILD%
if not exist "%XONE_APPLIANCE_OUTPUT%" mkdir "%XONE_APPLIANCE_OUTPUT%"
if exist "%XONE_APPLIANCE_OUTPUT%\runtime-capabilities.json" del /q "%XONE_APPLIANCE_OUTPUT%\runtime-capabilities.json"
if exist "%XONE_APPLIANCE_OUTPUT%\runtime-capabilities.json" exit /b 1
for /f "tokens=3" %%i in ('findstr /b /c:"#define XONE_VERSION " assets\branding\version.h') do set "XONE_APPLIANCE_VERSION=%%i"
set "XONE_APPLIANCE_COMMIT="
if exist .git for /f %%i in ('git rev-parse HEAD') do set "XONE_APPLIANCE_COMMIT=%%i"
if not defined XONE_APPLIANCE_COMMIT if exist release-manifest.json for /f %%i in ('powershell.exe -NoProfile -Command "(ConvertFrom-Json (Get-Content -Raw release-manifest.json)).BaseCommit"') do set "XONE_APPLIANCE_COMMIT=%%i"
if not defined XONE_APPLIANCE_VERSION exit /b 1
if not defined XONE_APPLIANCE_COMMIT exit /b 1
rc /nologo /d XONE_BUILD_PROFILE=\"%XONE_APPLIANCE_PROFILE%\" /d XONE_BUILD_COMMIT=\"%XONE_APPLIANCE_COMMIT%\" /i assets\branding /fo %XONE_APPLIANCE_BUILD%\app.res assets\branding\app.rc
if errorlevel 1 exit /b 1
cl /nologo /TC /std:c11 /O2 %XONE_APPLIANCE_DIAGNOSTICS% /W3 /wd4244 /wd4267 /D_CRT_SECURE_NO_WARNINGS /c src\mt76\mt76.c /Fo%XONE_APPLIANCE_BUILD%\mt76.obj
if errorlevel 1 exit /b 1
cl /nologo /TC /std:c11 /O2 %XONE_APPLIANCE_DIAGNOSTICS% /W4 /WX /c src\platform\xone_compat.c /Fo%XONE_APPLIANCE_BUILD%\xone_compat.obj
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /DNDEBUG /W4 /WX /utf-8 %XONE_APPLIANCE_DIAGNOSTICS% %XONE_APPLIANCE_RELEASE% /D XONE_NATIVE_USB /I third_party\vigem\include /c src\winusb_transport.cpp src\protocol.cpp src\gip_link.cpp src\auth.cpp src\session.cpp src\raw_gip.cpp src\input_mapping.cpp src\vigem_output.cpp src\native_gip_output.cpp src\native_audio_output.cpp src\usbip_native_codec.cpp src\usbip_native_core.cpp src\usbip_native_output.cpp src\main.cpp /Fo%XONE_APPLIANCE_BUILD%\
if errorlevel 1 exit /b 1
link /nologo %XONE_APPLIANCE_BUILD%\main.obj %XONE_APPLIANCE_BUILD%\winusb_transport.obj %XONE_APPLIANCE_BUILD%\protocol.obj %XONE_APPLIANCE_BUILD%\gip_link.obj %XONE_APPLIANCE_BUILD%\auth.obj %XONE_APPLIANCE_BUILD%\session.obj %XONE_APPLIANCE_BUILD%\raw_gip.obj %XONE_APPLIANCE_BUILD%\input_mapping.obj %XONE_APPLIANCE_BUILD%\vigem_output.obj %XONE_APPLIANCE_BUILD%\native_gip_output.obj %XONE_APPLIANCE_BUILD%\native_audio_output.obj %XONE_APPLIANCE_BUILD%\usbip_native_codec.obj %XONE_APPLIANCE_BUILD%\usbip_native_core.obj %XONE_APPLIANCE_BUILD%\usbip_native_output.obj %XONE_APPLIANCE_BUILD%\mt76.obj %XONE_APPLIANCE_BUILD%\xone_compat.obj %XONE_APPLIANCE_BUILD%\app.res setupapi.lib winusb.lib advapi32.lib xinput.lib bcrypt.lib uuid.lib runtimeobject.lib ws2_32.lib avrt.lib /out:"%XONE_APPLIANCE_OUTPUT%\xone-probe-cpp.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /DNDEBUG %XONE_APPLIANCE_DIAGNOSTICS% %XONE_APPLIANCE_RELEASE% src\background_host.cpp %XONE_APPLIANCE_BUILD%\winusb_transport.obj /Fo%XONE_APPLIANCE_BUILD%\background_host.obj /Fe"%XONE_APPLIANCE_OUTPUT%\xone-background.exe" /link /subsystem:windows %XONE_APPLIANCE_BUILD%\app.res ole32.lib uuid.lib propsys.lib setupapi.lib winusb.lib cfgmgr32.lib user32.lib advapi32.lib
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /DNDEBUG %XONE_APPLIANCE_DIAGNOSTICS% src\driver_binding.cpp %XONE_APPLIANCE_BUILD%\winusb_transport.obj /Fo%XONE_APPLIANCE_BUILD%\driver_binding.obj /Fe"%XONE_APPLIANCE_OUTPUT%\xone-bind.exe" /link %XONE_APPLIANCE_BUILD%\app.res setupapi.lib winusb.lib newdev.lib advapi32.lib uuid.lib
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 %XONE_APPLIANCE_DIAGNOSTICS% %XONE_APPLIANCE_RELEASE% /I src tests\session_tests.cpp %XONE_APPLIANCE_BUILD%\protocol.obj %XONE_APPLIANCE_BUILD%\gip_link.obj %XONE_APPLIANCE_BUILD%\auth.obj %XONE_APPLIANCE_BUILD%\session.obj %XONE_APPLIANCE_BUILD%\input_mapping.obj %XONE_APPLIANCE_BUILD%\mt76.obj %XONE_APPLIANCE_BUILD%\xone_compat.obj /Fo%XONE_APPLIANCE_BUILD%\session_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\session-tests.exe" /link bcrypt.lib
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\session-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /I src tests\appliance_config_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\appliance_config_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\appliance-config-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\appliance-config-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /I src tests\adapter_catalog_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\adapter_catalog_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\adapter-catalog-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\adapter-catalog-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /I src tests\radio_restart_backoff_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\radio_restart_backoff_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\radio-restart-backoff-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\radio-restart-backoff-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /I src tests\radio_idle_power_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\radio_idle_power_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\radio-idle-power-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\radio-idle-power-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 %XONE_APPLIANCE_DIAGNOSTICS% /I src tests\control_media_queue_tests.cpp %XONE_APPLIANCE_BUILD%\protocol.obj %XONE_APPLIANCE_BUILD%\gip_link.obj /Fo%XONE_APPLIANCE_BUILD%\control_media_queue_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\control-media-queue-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\control-media-queue-tests.exe"
if errorlevel 1 exit /b 1
if "%XONE_APPLIANCE_TRACES%"=="false" (
    cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /DNDEBUG %XONE_APPLIANCE_DIAGNOSTICS% %XONE_APPLIANCE_RELEASE% /I src tests\diagnostics_disabled_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\diagnostics_disabled_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\diagnostics-disabled-tests.exe"
    if errorlevel 1 exit /b 1
    "%XONE_APPLIANCE_OUTPUT%\diagnostics-disabled-tests.exe" work\disabled-journal-test-%RANDOM%-%RANDOM%
    if errorlevel 1 exit /b 1
)
cl /nologo /std:c++20 /EHsc /O2 /DNDEBUG /W4 /WX /utf-8 %XONE_APPLIANCE_DIAGNOSTICS% /I src tests\runtime_state_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\runtime_state_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\runtime-state-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\runtime-state-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /DNDEBUG /W4 /WX /utf-8 %XONE_APPLIANCE_DIAGNOSTICS% %XONE_APPLIANCE_RELEASE% /I src tests\radio_tx_queue_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\radio_tx_queue_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\radio-tx-queue-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\radio-tx-queue-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /DNDEBUG /W4 /WX /utf-8 /I src tests\usb_write_completion_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\usb_write_completion_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\usb-write-completion-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\usb-write-completion-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /DNDEBUG /W4 /WX /utf-8 %XONE_APPLIANCE_DIAGNOSTICS% /I src tests\usb_rx_pool_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\usb_rx_pool_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\usb-rx-pool-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\usb-rx-pool-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /DNDEBUG %XONE_APPLIANCE_DIAGNOSTICS% %XONE_APPLIANCE_RELEASE% /I src tests\host_recovery_tests.cpp %XONE_APPLIANCE_BUILD%\winusb_transport.obj /Fo%XONE_APPLIANCE_BUILD%\host_recovery_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\host-recovery-tests.exe" /link /subsystem:console ole32.lib uuid.lib propsys.lib setupapi.lib winusb.lib cfgmgr32.lib user32.lib advapi32.lib
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\host-recovery-tests.exe"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W4 /WX /utf-8 %XONE_APPLIANCE_RELEASE% /I src tests\audio_profile_tests.cpp /Fo%XONE_APPLIANCE_BUILD%\audio_profile_tests.obj /Fe"%XONE_APPLIANCE_OUTPUT%\audio-profile-tests.exe"
if errorlevel 1 exit /b 1
"%XONE_APPLIANCE_OUTPUT%\audio-profile-tests.exe"
if errorlevel 1 exit /b 1
> "%XONE_APPLIANCE_OUTPUT%\runtime-capabilities.json" echo {"Version":%XONE_APPLIANCE_VERSION%,"BaseCommit":"%XONE_APPLIANCE_COMMIT%","RuntimeState":"memory-v1","DefaultAudioProfile":"%XONE_APPLIANCE_DEFAULT%","DefaultHeadsetReceiveMode":"low-latency","PacketTrace":%XONE_APPLIANCE_TRACES%,"AudioTrace":%XONE_APPLIANCE_TRACES%,"DiagnosticJournal":%XONE_APPLIANCE_TRACES%,"AudioTelemetryEnabled":%XONE_APPLIANCE_TELEMETRY%}
exit /b 0
