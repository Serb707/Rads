# Prepares what app.rc embeds in the exe, when its sources have changed:
#   src\engine.cab    the lighting engine (third_party\openrgb)
#   src\fans.cab      the fan helper (src\fans\*.cs, compiled here) with its libraries and driver setup (third_party\fans)
# Run by build.bat, which puts the C# compiler on the PATH.
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent

function Test-Outdated($target, $sources) {
    if (-not (Test-Path $target)) { return $true }
    $time = (Get-Item $target).LastWriteTimeUtc
    foreach ($s in $sources) { if ($s.LastWriteTimeUtc -gt $time) { return $true } }
    return $false
}

function New-Cabinet($name, $files) {
    $ddf = Join-Path $env:TEMP "serbiaware-$name.ddf"
    $lines = @(".OPTION EXPLICIT", ".Set CabinetNameTemplate=$name", ".Set DiskDirectoryTemplate=`"$root\src`"",
        ".Set MaxDiskSize=0", ".Set Cabinet=on", ".Set Compress=on", ".Set CompressionType=LZX", ".Set CompressionMemory=21",
        ".Set RptFileName=nul", ".Set InfFileName=nul")
    foreach ($f in $files) { $lines += "`"$($f.FullName)`"" }
    [IO.File]::WriteAllLines($ddf, $lines)
    & makecab.exe /F $ddf | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "makecab failed for $name" }
    Remove-Item $ddf
    "{0}: {1:N1} MB from {2} files" -f $name, ((Get-Item "$root\src\$name").Length / 1MB), @($files).Count
}

$rgb = @(Get-ChildItem "$root\third_party\openrgb" -File)
if (Test-Outdated "$root\src\engine.cab" $rgb) { New-Cabinet "engine.cab" $rgb }

$libs = @(Get-ChildItem "$root\third_party\fans" -File)
$code = @(Get-ChildItem "$root\src\fans" -Filter *.cs)
if (Test-Outdated "$root\src\fans.cab" ($libs + $code)) {
    New-Item -ItemType Directory -Force "$root\build" | Out-Null
    $exe = "$root\build\FanHelper.exe"
    & csc.exe /nologo /optimize /deterministic /warn:4 /target:winexe /platform:x64 "/out:$exe" "/reference:$root\third_party\fans\LibreHardwareMonitorLib.dll" $code.FullName
    if ($LASTEXITCODE -ne 0) { throw "The fan helper did not compile" }
    New-Cabinet "fans.cab" ($libs + (Get-Item $exe))
}
