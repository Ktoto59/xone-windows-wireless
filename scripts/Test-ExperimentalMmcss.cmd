@echo off
setlocal
set "XONE_AUDIO_PROFILE="
set "XONE_MMCSS_MODE="
set "XONE_MMCSS_RX_MODE="
pushd "%~dp0.."
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "XONE_MMCSS_VS=%%i"
if not defined XONE_MMCSS_VS exit /b 1
call "%XONE_MMCSS_VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 exit /b 1
if not exist build mkdir build
if not exist work\mmcss-experiment mkdir work\mmcss-experiment
cl /nologo /DXONE_ENABLE_AUDIO_TELEMETRY=1 /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /I src tests\audio_profile_tests.cpp /Fobuild\audio_profile_tests.obj /Fework\mmcss-experiment\audio-profile-tests.exe
if errorlevel 1 exit /b 1
work\mmcss-experiment\audio-profile-tests.exe
if not "%errorlevel%"=="0" exit /b 1
cl /nologo /DXONE_ENABLE_AUDIO_TELEMETRY=1 /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /I src tests\experimental_mmcss_tests.cpp /Fobuild\experimental_mmcss_tests.obj /Fework\mmcss-experiment\mmcss-tests.exe
if errorlevel 1 exit /b 1
work\mmcss-experiment\mmcss-tests.exe
if not "%errorlevel%"=="0" exit /b 1
cl /nologo /DXONE_ENABLE_AUDIO_TELEMETRY=1 /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /I src tests\receiver_mmcss_tests.cpp /Fobuild\receiver_mmcss_tests.obj /Fework\mmcss-experiment\receiver-mmcss-tests.exe
if errorlevel 1 exit /b 1
work\mmcss-experiment\receiver-mmcss-tests.exe
if not "%errorlevel%"=="0" exit /b 1
cl /nologo /DXONE_ENABLE_AUDIO_TELEMETRY=1 /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /I src tests\radio_tx_queue_tests.cpp /Fobuild\mmcss_radio_tx_queue_tests.obj /Fework\mmcss-experiment\radio-tx-queue-tests.exe
if errorlevel 1 exit /b 1
work\mmcss-experiment\radio-tx-queue-tests.exe
exit /b %errorlevel%
