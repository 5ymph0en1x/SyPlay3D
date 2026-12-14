# Configures (once) and builds. Usage: .\build.ps1 [-Config Release|Debug]
param([string]$Config = 'Release', [string]$LeiaSdk)
$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build'
if ($LeiaSdk -or -not (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
    $options = @()
    if ($LeiaSdk) { $options += "-DLEIASR_SDK:PATH=$((Resolve-Path -LiteralPath $LeiaSdk).Path)" }
    cmake -S $PSScriptRoot -B $build -G 'Visual Studio 17 2022' -A x64 @options
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
cmake --build $build --config $Config --parallel 1 -- /nr:false /v:minimal /nologo
exit $LASTEXITCODE
