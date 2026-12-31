# Builds the app and makes it easy to run and share:
#   dist\Rads\  (exe + Read me.txt)
#   dist\Rads.zip
#   Rads.exe in the project folder
#   Desktop\Rads.exe and Desktop\Rads.zip
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
& cmd /c "`"$root\build.bat`""
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

$name = "Rads"
$dist = Join-Path $root "dist"
$folder = Join-Path $dist $name
$zip = Join-Path $dist "Rads.zip"
New-Item -ItemType Directory -Force $folder | Out-Null
Copy-Item "$root\build\Rads.exe" "$folder\$name.exe" -Force
Copy-Item "$PSScriptRoot\Read me.txt" "$folder\Read me.txt" -Force
if (Test-Path "$folder\Licenses") { Remove-Item "$folder\Licenses" -Recurse -Force }   # made by this script
foreach ($part in "openrgb", "fans", "winutil") {                                     # the GPL and MPL ask for these
    New-Item -ItemType Directory -Force "$folder\Licenses\$part" | Out-Null
    Copy-Item "$root\third_party\$part\*.txt" "$folder\Licenses\$part" -Force
}
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $folder -DestinationPath $zip

$desktop = [Environment]::GetFolderPath("Desktop")
Copy-Item $zip "$desktop\Rads.zip" -Force
$locked = $false
foreach ($place in $root, $desktop) {
    try { Copy-Item "$folder\$name.exe" "$place\$name.exe" -Force }
    catch [System.IO.IOException] {
        Write-Warning "The app is open, so $place\$name.exe was not replaced. Use Settings > Exit, then run package.bat again."
        $locked = $true
    }
}
if ($locked) { exit 1 }
"Ready:"
"  $root\$name.exe"
"  $desktop\$name.exe"
"  $desktop\Rads.zip  (send this one)"
