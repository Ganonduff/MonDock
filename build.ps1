# Compile MonDock.exe avec le compilateur fourni avec Windhawk (LLVM-MinGW).
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$clang = if ($env:CLANG) { $env:CLANG } else { 'C:\Windhawk\Compiler\bin\clang++.exe' }
if (-not (Test-Path $clang)) { throw "Compilateur introuvable : $clang" }

& $clang --target=x86_64-w64-mingw32 -std=c++17 -O2 -s -static -municode -mwindows `
    -Wall -Wno-missing-braces `
    "$here\main.cpp" -o "$here\MonDock.exe" `
    -lshell32 -lole32 -loleaut32 -luuid -lgdiplus -lshlwapi -ldwmapi -lpropsys `
    -ladvapi32 -lversion -luser32 -lgdi32
if ($LASTEXITCODE -ne 0) { throw "Échec de la compilation" }
Write-Host "OK : $here\MonDock.exe"
