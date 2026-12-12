# Configures (once) and builds. Usage: .\build.ps1 [-Config Release|Debug]
param([string]$Config = 'Release')
$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build'
if (-not (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
    cmake -S $PSScriptRoot -B $build -G 'Visual Studio 17 2022' -A x64
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
cmake --build $build --config $Config --parallel 1 -- /nr:false /v:minimal /nologo
exit $LASTEXITCODE
