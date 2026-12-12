param(
    [string]$Device = "",
    [string]$Feed = "feed.json",
    [string]$Adb = "adb"
)

$ErrorActionPreference = "Stop"
if (-not (Test-Path $Feed)) { throw "feed not found: $Feed" }

$target = if ($Device) { @("-s", $Device) } else { @() }
$remote = "/sdcard/Android/data/com.avplay.vr/files/feed.json"

& $Adb @target shell mkdir -p /sdcard/Android/data/com.avplay.vr/files
& $Adb @target push $Feed $remote
& $Adb @target shell am force-stop com.avplay.vr
& $Adb @target shell am start -n com.avplay.vr/.MainActivity
Write-Host "==> feed pushed to $remote"
