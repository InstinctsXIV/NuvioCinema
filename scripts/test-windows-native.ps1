$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (-not (Test-Path $vswhere)) { throw 'Install Microsoft C++ Build Tools.' }
$vcvars = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'VC/Auxiliary/Build/vcvars64.bat' | Select-Object -First 1
if (-not $vcvars) { throw 'The x64 Microsoft C++ compiler is unavailable.' }
$testDir = Join-Path $repoRoot 'composeApp/build/native-tests'
New-Item -ItemType Directory -Force -Path $testDir | Out-Null
$source = Join-Path $repoRoot 'composeApp/src/desktopMain/native/windows/playback_policy_test.cpp'
$testExe = Join-Path $testDir 'playback-policy-test.exe'
$testObj = Join-Path $testDir 'playback-policy-test.obj'
$batch = Join-Path $testDir 'run-test.bat'
@"
@echo off
call "$vcvars"
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /W4 /Fe:"$testExe" /Fo:"$testObj" "$source"
if errorlevel 1 exit /b 1
"$testExe"
"@ | Set-Content $batch
& $batch
if ($LASTEXITCODE -ne 0) { throw 'Native playback policy test failed.' }
