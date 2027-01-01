@echo off
setlocal
cd /d "%~dp0"

where cl >nul 2>nul
if not errorlevel 1 goto build

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto novs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto novs

:build
if not exist build mkdir build
powershell -NoProfile -ExecutionPolicy Bypass -File tools\make-engine.ps1
if errorlevel 1 exit /b 1
rc /nologo /fo build\app.res src\app.rc
if errorlevel 1 exit /b 1
cl /nologo /MP /O2 /EHsc /std:c++20 /W4 /utf-8 /MT /DUNICODE /D_UNICODE /Fobuild\ /Febuild\Rads.exe src\main.cpp src\ColorEngine.cpp src\Vibrance.cpp src\Profiles.cpp src\Overlay.cpp src\DisplayModes.cpp src\Rgb.cpp src\RgbEngine.cpp src\Bundle.cpp src\Fans.cpp src\Elevate.cpp src\Tweaks.cpp src\Bass.cpp src\Fps.cpp src\RustGfx.cpp src\Holo.cpp src\HoloShader.cpp src\HoloCompute.cpp src\Quiet.cpp src\Zoom.cpp src\Meter.cpp build\app.res /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED
if errorlevel 1 exit /b 1
echo.
echo Built build\Rads.exe
exit /b 0

:novs
echo The MSVC C++ compiler was not found.
echo Install "Desktop development with C++" in the Visual Studio Installer, then run build.bat again.
exit /b 1
