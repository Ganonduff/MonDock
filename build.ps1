# Compile MonDock.exe avec LLVM-MinGW (https://github.com/mstorsjo/llvm-mingw).
# Le compilateur : $env:CLANG s'il est défini, sinon clang++ trouvé dans le PATH,
# sinon C:\llvm-mingw\bin\clang++.exe.
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$clang = $env:CLANG
if (-not $clang) {
    $found = Get-Command clang++ -ErrorAction SilentlyContinue
    $clang = if ($found) { $found.Source } else { 'C:\llvm-mingw\bin\clang++.exe' }
}
if (-not (Test-Path $clang)) { throw "Compilateur introuvable : $clang (définis `$env:CLANG)" }

& $clang --target=x86_64-w64-mingw32 -std=c++17 -O2 -s -static -municode -mwindows `
    -Wall -Wno-missing-braces `
    "$here\main.cpp" -o "$here\MonDock.exe" `
    -lshell32 -lole32 -loleaut32 -luuid -lgdiplus -lshlwapi -ldwmapi -lpropsys `
    -ladvapi32 -lversion -luser32 -lgdi32 -lwinhttp
if ($LASTEXITCODE -ne 0) { throw "Échec de la compilation" }
Write-Host "OK : $here\MonDock.exe"
