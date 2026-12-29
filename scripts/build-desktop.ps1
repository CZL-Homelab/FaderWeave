# SPDX-License-Identifier: AGPL-3.0-only
[CmdletBinding()]
param(
    [switch]$SelfTest,
    [ValidateSet('development', 'preview', 'custom')][string]$Channel = 'development',
    [ValidateRange(1, 2)][int]$BuildJobs = 1
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$Channel = $Channel.ToLowerInvariant()
$suffix = if ($Channel -eq 'development') { '' } else { "-$Channel" }
$build = Join-Path $root ".private\windows-x64$suffix"
$cache = Join-Path $root '.private\sdk-webview2'
$command = Get-Command cmake.exe -ErrorAction SilentlyContinue
if ($command) {
    $cmake = $command.Source
} else {
    $finder = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (!(Test-Path -LiteralPath $finder)) { throw 'Install CMake and the Visual Studio C++ desktop workload.' }
    $cmake = & $finder -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.CMake.Project -find 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' |
        Select-Object -First 1
    if (!$cmake) { throw 'CMake 3.24 or newer was not found.' }
}
$ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
& $cmake -S (Join-Path $root 'apps\windows') -B $build -A x64 "-DFW_SDK_CACHE=$cache" "-DFW_BUILD_CHANNEL=$Channel"
if ($LASTEXITCODE) { throw 'Desktop configuration failed' }
& $cmake --build $build --config Release --parallel $BuildJobs
if ($LASTEXITCODE) { throw 'Desktop build failed' }
& $ctest --test-dir $build -C Release --output-on-failure
if ($LASTEXITCODE) { throw 'Native tests failed' }
$app = Join-Path $build 'Release\FaderWeave.exe'
if ($SelfTest) {
    $test = Start-Process -FilePath $app -ArgumentList '--self-test' -WindowStyle Hidden -PassThru
    if (!$test.WaitForExit(45000)) {
        $test.Kill()
        throw 'Hidden WebView2 check timed out'
    }
    if ($test.ExitCode -ne 0) { throw "Hidden WebView2 test failed with code $($test.ExitCode)" }
    Write-Output 'Hidden WebView2 mixer and graph check passed.'
}
Write-Output $app
