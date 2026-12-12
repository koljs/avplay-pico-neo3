param(
    [string]$Device = "",
    [switch]$Release,
    [string]$Adb = "adb"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$apk = if ($Release) { "$root\app\build\outputs\apk\release\app-release.apk" }
       else          { "$root\app\build\outputs\apk\debug\app-debug.apk" }
if (-not (Test-Path $apk)) { throw "APK not found: $apk  (run tools/build.ps1 first)" }

$target = if ($Device) { @("-s", $Device) } else { @() }

Write-Host "==> install $apk"
& $Adb @target install -r $apk
Write-Host "==> start com.avplay.vr/.MainActivity"
& $Adb @target shell am force-stop com.avplay.vr
& $Adb @target shell am start -n com.avplay.vr/.MainActivity

Write-Host "==> logcat (Ctrl+C to stop)"
& $Adb @target logcat -s avplayvr:V AvPlayVR:D
