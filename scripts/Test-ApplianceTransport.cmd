@echo off
rem SPDX-License-Identifier: GPL-2.0-or-later
setlocal
pushd "%~dp0.."
set "XONE_FLAVOR=release"
set "XONE_COUNTERS=0"
set "XONE_SUITES=usbip_native_codec_tests usbip_native_core_tests usbip_audio_recovery_tests native_route_recovery_tests usb_import_recovery_tests"
if /i "%~1"=="--diagnostics" (
    set "XONE_FLAVOR=diagnostic"
    set "XONE_COUNTERS=1"
    set "XONE_SUITES=%XONE_SUITES% usbip_pcm_continuity_tests"
) else if /i not "%~1"=="--release" exit /b 2
set "XONE_OBJ=build\appliance-%XONE_FLAVOR%"
set "XONE_TEST_CANDIDATE=outputs\appliance-%XONE_FLAVOR%"
if not exist "%XONE_TEST_CANDIDATE%\runtime-capabilities.json" (
    echo Build-Appliance.cmd %~1 must complete first.
    exit /b 1
)
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "XONE_TRANSPORT_VS=%%i"
if not defined XONE_TRANSPORT_VS exit /b 1
call "%XONE_TRANSPORT_VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 exit /b 1
if not exist work mkdir work
rem Use the ABI and the object files of this exact appliance profile.
set "XONE_FLAGS=/nologo /O2 /std:c++20 /EHsc /W4 /WX /utf-8 /DNDEBUG /DXONE_DEFAULT_AUDIO_PROFILE_P3 /DXONE_DISABLE_DIAGNOSTICS /DXONE_DISABLE_AUDIO_TRACE /DXONE_DISABLE_VERBOSE_TRACE /DXONE_NATIVE_USB /DXONE_ENABLE_AUDIO_TELEMETRY=%XONE_COUNTERS% /I src"
set "XONE_MODULES=%XONE_OBJ%\usbip_native_core.obj %XONE_OBJ%\usbip_native_codec.obj %XONE_OBJ%\gip_link.obj %XONE_OBJ%\protocol.obj %XONE_OBJ%\usbip_native_output.obj ws2_32.lib avrt.lib"
for %%t in (%XONE_SUITES% usbip_native_server_probe) do (
    cl %XONE_FLAGS% tests\%%t.cpp %XONE_MODULES% /Fo%XONE_OBJ%\%%t.obj /Fe%XONE_TEST_CANDIDATE%\%%t.exe
    if errorlevel 1 exit /b 1
    if not "%%t"=="usbip_native_server_probe" (
        "%XONE_TEST_CANDIDATE%\%%t.exe"
        if errorlevel 1 exit /b 1
    )
)
set "XONE_TEST_USBIP_PROBE=%CD%\%XONE_TEST_CANDIDATE%\usbip_native_server_probe.exe"
set "XONE_TEST_DISABLE_JOURNAL=1"
python -B -m unittest discover -s tests -p usbip_native_transport_tests.py
if errorlevel 1 exit /b 1
python -B -m unittest discover -s tests -p runtime_state_integration_tests.py
if errorlevel 1 exit /b 1
popd
exit /b 0
