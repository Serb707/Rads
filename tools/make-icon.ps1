# Generates src\app.ico from the logo code in src\Meter.cpp. Run it after changing the logo.
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$out = Join-Path $root "build\icon"
New-Item -ItemType Directory -Force $out | Out-Null
$bat = Join-Path $out "make.bat"
Set-Content $bat -Encoding ascii -Value "@echo off", "call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>nul", "cd /d `"$out`"",
    "cl /nologo /O2 /EHsc /std:c++20 /utf-8 /W4 /MT /DUNICODE /D_UNICODE /Femake-icon.exe `"$root\tools\make-icon.cpp`" `"$root\src\Meter.cpp`" || exit /b 1",
    ".\make-icon.exe `"$root\src\app.ico`""
& cmd /c "`"$bat`""
if ($LASTEXITCODE -ne 0) { throw "The icon was not made" }
"wrote $root\src\app.ico"