param(
    [string]$QtPrefix = 'C:\Qt\6.5.1\mingw_64',
    [string]$QtTools = 'C:\Qt\Tools',
    [ValidateSet('Debug', 'RelWithDebInfo', 'Release')]
    [string]$Configuration = 'RelWithDebInfo',
    [switch]$Deploy
)
$ErrorActionPreference = 'Stop'
$source = $PSScriptRoot
$build = Join-Path (Split-Path $PSScriptRoot -Parent) 'build-codex-admin'
$cmake = Join-Path $QtTools 'CMake_64\bin\cmake.exe'
$ninja = Join-Path $QtTools 'Ninja\ninja.exe'
$compiler = Join-Path $QtTools 'mingw1120_64\bin\g++.exe'
foreach ($required in @($cmake, $ninja, $compiler, (Join-Path $QtPrefix 'bin\qmake.exe'))) {
    if (-not (Test-Path $required)) { throw "Required tool not found: $required" }
}
$priorPath = $env:PATH
try {
    $env:PATH = "$QtPrefix\bin;$QtTools\mingw1120_64\bin;$QtTools\Ninja;$priorPath"
    & $cmake -S $source -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Configuration" "-DCMAKE_PREFIX_PATH=$QtPrefix" "-DCMAKE_MAKE_PROGRAM=$ninja" "-DCMAKE_CXX_COMPILER=$compiler"
    if ($LASTEXITCODE -ne 0) { throw 'Admin configure failed.' }
    & $cmake --build $build --parallel
    if ($LASTEXITCODE -ne 0) { throw 'Admin build failed.' }
    if ($Deploy) {
        $deployTool = Join-Path $QtPrefix 'bin\windeployqt.exe'
        if (-not (Test-Path $deployTool)) { throw "Required tool not found: $deployTool" }
        $mode = if ($Configuration -eq 'Debug') { '--debug' } else { '--release' }
        & $deployTool $mode --qmldir (Join-Path $source 'qml') (Join-Path $build 'TetrisAdmin.exe')
        if ($LASTEXITCODE -ne 0) { throw 'Admin Qt dependency packaging failed.' }
    }
    Write-Host "Built native admin: $build\TetrisAdmin.exe"
}
finally { $env:PATH = $priorPath }
