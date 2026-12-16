# Compila todo y deja los entregables en .\dist
#   dist\PhoneWebcam-Windows\PhoneWebcam.exe   (app de Windows + camara virtual)
#   dist\PhoneWebcam.apk                       (app de Android)
param([switch]$SkipAndroid, [switch]$SkipWindows)
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$dist = Join-Path $root "dist"
New-Item -ItemType Directory -Force $dist | Out-Null

if (-not $SkipWindows) {
    Write-Host "== Camara virtual (C++) ==" -ForegroundColor Cyan
    cmake -S "$root\windows\vcam" -B "$root\windows\vcam\build" -G "Visual Studio 17 2022" -A x64
    if ($LASTEXITCODE) { throw "cmake configure fallo" }
    cmake --build "$root\windows\vcam\build" --config Release
    if ($LASTEXITCODE) { throw "cmake build fallo" }

    Write-Host "== App de Windows (C#) ==" -ForegroundColor Cyan
    $out = Join-Path $dist "PhoneWebcam-Windows"
    dotnet publish "$root\windows\app\PhoneWebcam.csproj" -c Release -o $out
    if ($LASTEXITCODE) { throw "dotnet publish fallo" }
}

if (-not $SkipAndroid) {
    Write-Host "== App de Android ==" -ForegroundColor Cyan
    Push-Location "$root\android"
    try {
        .\gradlew.bat assembleRelease
        if ($LASTEXITCODE) { throw "gradle fallo" }
    } finally { Pop-Location }
    Copy-Item "$root\android\app\build\outputs\apk\release\app-release.apk" (Join-Path $dist "PhoneWebcam.apk") -Force
}

Write-Host "`nListo. Entregables en $dist" -ForegroundColor Green
