@echo off
setlocal
pushd "%~dp0.."
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "XONE_TRACE_VS=%%i"
if not defined XONE_TRACE_VS exit /b 1
call "%XONE_TRACE_VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 exit /b 1
if not exist outputs\audio-trace mkdir outputs\audio-trace
for %%v in (enabled disabled) do (
    set "XONE_TRACE_DEFINE="
    if "%%v"=="disabled" set "XONE_TRACE_DEFINE=/DXONE_DISABLE_AUDIO_TRACE"
    call :variant %%v
    if errorlevel 1 exit /b 1
)
cl /nologo /DXONE_ENABLE_AUDIO_TELEMETRY=1 /std:c++20 /EHsc /O2 /DNDEBUG /W4 /WX /utf-8 /I src src\audio_trace_reader.cpp /Fobuild\audio-trace-enabled\reader.obj /Feoutputs\audio-trace\xone-audio-trace.exe
if errorlevel 1 exit /b 1
cl /nologo /DXONE_ENABLE_AUDIO_TELEMETRY=1 /std:c++20 /EHsc /O2 /DNDEBUG /W4 /WX /utf-8 /I src tests\audio_trace_fixture.cpp /Fobuild\audio-trace-enabled\fixture.obj /Feoutputs\audio-trace\fixture.exe
if errorlevel 1 exit /b 1
python -m unittest discover -s tests -p audio_trace_reader_tests.py
if errorlevel 1 exit /b 1
exit /b 0
:variant
if not exist build\audio-trace-%1 mkdir build\audio-trace-%1
cl /nologo /DXONE_ENABLE_AUDIO_TELEMETRY=1 /std:c++20 /EHsc /O2 /DNDEBUG /DXONE_DISABLE_DIAGNOSTICS %XONE_TRACE_DEFINE% /W4 /WX /utf-8 /I src /c src\protocol.cpp src\gip_link.cpp src\usbip_native_codec.cpp src\usbip_native_core.cpp /Fobuild\audio-trace-%1\
if errorlevel 1 exit /b 1
cl /nologo /DXONE_ENABLE_AUDIO_TELEMETRY=1 /std:c++20 /EHsc /O2 /DNDEBUG /DXONE_DISABLE_DIAGNOSTICS %XONE_TRACE_DEFINE% /W4 /WX /utf-8 /I src tests\audio_trace_tests.cpp build\audio-trace-%1\protocol.obj build\audio-trace-%1\gip_link.obj build\audio-trace-%1\usbip_native_codec.obj build\audio-trace-%1\usbip_native_core.obj /Fobuild\audio-trace-%1\tests.obj /Feoutputs\audio-trace\tests-%1.exe
if errorlevel 1 exit /b 1
outputs\audio-trace\tests-%1.exe
exit /b %errorlevel%
