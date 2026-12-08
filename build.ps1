param(
    [string]$Compiler = 'i686-w64-mingw32-clang++.exe',
    [string]$OutputDirectory = (Join-Path $PSScriptRoot 'build'),
    # Also build Enable-Split.exe, the older injector. dinput8.dll makes it unnecessary.
    [switch]$WithInjector
)

$ErrorActionPreference = 'Stop'
$compilerPath = (Get-Command $Compiler -CommandType Application).Source
$stripPath = Join-Path (Split-Path $compilerPath -Parent) 'llvm-strip.exe'
$output = (New-Item -ItemType Directory -Force -Path $OutputDirectory).FullName
$commonFlags = @('-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-static',
                 '-Wl,--no-insert-timestamp')
$modSource = Join-Path $PSScriptRoot 'split.cpp'
$modBinary = Join-Path $output 'TCS-Split-Prototype.dll'
$loaderSource = Join-Path $PSScriptRoot 'attach.cpp'
$loaderBinary = Join-Path $output 'Enable-Split.exe'
$proxySource = Join-Path $PSScriptRoot 'proxy.cpp'
$proxyBinary = Join-Path $output 'dinput8.dll'

& $compilerPath @commonFlags -shared '-Wl,--kill-at' $modSource -o $modBinary
if ($LASTEXITCODE -ne 0) { throw 'The mod DLL failed to build.' }

& $stripPath --strip-all $modBinary
if ($LASTEXITCODE -ne 0) { throw 'Could not strip the mod DLL debug information.' }

if ($WithInjector) {
    & $compilerPath @commonFlags -s -municode $loaderSource -lbcrypt -o $loaderBinary
    if ($LASTEXITCODE -ne 0) { throw 'The mod launcher failed to build.' }
}

# In-process loader that the game picks up as dinput8.dll. Works on Windows, Wine and Proton.
& $compilerPath @commonFlags -shared '-Wl,--kill-at' $proxySource -o $proxyBinary
if ($LASTEXITCODE -ne 0) { throw 'The dinput8 loader failed to build.' }

& $stripPath --strip-all $proxyBinary
if ($LASTEXITCODE -ne 0) { throw 'Could not strip the dinput8 loader debug information.' }
