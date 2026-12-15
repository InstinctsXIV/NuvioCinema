param(
    [string[]]$Tasks = @(':composeApp:createDistributable', ':composeApp:desktopTest'),
    [string]$JavaHome = $env:JAVA_HOME,
    [string]$WebView2Root = $env:WEBVIEW2_ROOT
)
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$workRoot = Split-Path $repoRoot -Parent
if (-not $JavaHome) {
    $JavaHome = (Get-ChildItem (Join-Path $workRoot 'toolchains/java17') -Directory | Select-Object -First 1).FullName
}
if (-not (Test-Path (Join-Path $JavaHome 'bin/javac.exe'))) { throw 'Set JAVA_HOME to a Java 17 JDK.' }
if (-not $WebView2Root) { $WebView2Root = Join-Path $workRoot 'toolchains/webview2' }
if (-not (Test-Path (Join-Path $WebView2Root 'build/native/include/WebView2.h'))) { throw 'Set WEBVIEW2_ROOT to an extracted WebView2 SDK.' }
$env:JAVA_HOME = $JavaHome
$env:PATH = "$JavaHome/bin;$env:PATH"
$env:GRADLE_USER_HOME = Join-Path $workRoot 'gradle-home'
# An unavailable AF_UNIX directory makes Java 17 fall back to TCP IPC.
# This avoids the observed Windows socket error without changing system settings.
$ipcPath = Join-Path $workRoot 'gradle-ipc-tcp-fallback'
if (Test-Path $ipcPath) { throw "The IPC fallback path must not exist: $ipcPath" }
$env:JAVA_TOOL_OPTIONS = "$env:JAVA_TOOL_OPTIONS -Djdk.net.unixdomain.tmpdir=$ipcPath".Trim()
$localProperties = Join-Path $repoRoot 'local.properties'
if (-not (Test-Path $localProperties)) {
    '# Local development. Add your own service API configuration here.' | Set-Content $localProperties
}
Push-Location $repoRoot
try {
    & ./gradlew.bat @Tasks "-Pnuvio.webview2.dir=$WebView2Root" `
        '-Dorg.gradle.jvmargs=-Xmx2g -Dfile.encoding=UTF-8' `
        '-Pkotlin.daemon.jvmargs=-Xmx4g -XX:+UseG1GC' '-Pkotlin.native.ignoreDisabledTargets=true' `
        '-Pkotlin.native.enableKlibsCrossCompilation=false' `
        --max-workers=2 --no-daemon --no-configuration-cache --console=plain
    if ($LASTEXITCODE -ne 0) { throw "Gradle failed with exit code $LASTEXITCODE" }
} finally { Pop-Location }
