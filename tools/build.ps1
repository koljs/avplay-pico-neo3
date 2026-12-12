param(
    [switch]$Release,
    [string]$JavaHome = "C:\Program Files\Eclipse Adoptium\jdk-17.0.18.8-hotspot",
    [string]$AndroidHome = "D:\sdk"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot

if (Test-Path $JavaHome) { $env:JAVA_HOME = $JavaHome }
if (Test-Path $AndroidHome) { $env:ANDROID_HOME = $AndroidHome }

$gradle = (Get-Command gradle -ErrorAction SilentlyContinue).Source
if (-not $gradle) {
    foreach ($p in @("C:\gradle-8.2\bin\gradle.bat", "$root\gradlew.bat")) {
        if (Test-Path $p) { $gradle = $p; break }
    }
}
if (-not $gradle) { throw "gradle not found (install Gradle 8.2+ or drop gradlew.bat here)" }

$task = if ($Release) { ":app:assembleRelease" } else { ":app:assembleDebug" }
Write-Host "==> $task"
& $gradle -p $root $task --console=plain

$apk = if ($Release) { "$root\app\build\outputs\apk\release\app-release.apk" }
       else          { "$root\app\build\outputs\apk\debug\app-debug.apk" }
if (Test-Path $apk) {
    $size = "{0:N1} MB" -f ((Get-Item $apk).Length / 1MB)
    Write-Host "==> APK: $apk ($size)"
} else {
    throw "build finished but APK not found: $apk"
}
