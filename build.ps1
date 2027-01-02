# build.ps1: the programs for the computer, as they are released. The same code and the same compilers give the same files, whatever folder this lies in.
#
#   .\build.ps1          the window and the command line
#   .\build.ps1 -All     the shader translator before them (.NET 10), and the shader compiler with the port's own shaders (MSYS2 in C:\msys64)
#
# nasm 3.01 (nasm.us) has to be there, in the path or as NASM: the quick ways of the two codecs that pack the game's films smaller are written for it.
#
# The runtime for the console is built with devkitPro's tools: make -C runtime/app FRONT=game, then runtime/npdm.sh.
param([switch]$All)
$ErrorActionPreference = 'Continue' # what a program says on its second output is no failure; its exit code tells
$here = $PSScriptRoot

if ($All) {
    & (Join-Path $here 'translator\build.ps1')
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $env:MSYSTEM = 'UCRT64'
    $unix = '/' + $here.Substring(0, 1).ToLower() + $here.Substring(2).Replace('\', '/')
    & C:\msys64\usr\bin\bash.exe -lc "cd '$unix' && bash compiler/build.sh && bash compiler/own.sh"
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

if (-not $env:NASM) { $env:NASM = (Get-Command nasm -ErrorAction SilentlyContinue).Source }
if (-not $env:NASM) { 'nasm is missing (nasm.us, 3.01): put it into the path, or its place into $env:NASM'; exit 1 }

$cargo = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $env:USERPROFILE '.cargo' }
$rust = (& rustc --print sysroot).Trim()
$flags = @('-C', 'target-feature=+crt-static', '-C', 'link-arg=/Brepro', '-C', 'link-arg=/PDBALTPATH:none', "--remap-path-prefix=$cargo=cargo", "--remap-path-prefix=$rust=rust", "--remap-path-prefix=$here=p3r")
$env:CARGO_ENCODED_RUSTFLAGS = $flags -join [char]0x1f
Push-Location $here
cargo build --release --locked
$ok = $LASTEXITCODE
Pop-Location
if ($ok -ne 0) { exit $ok }
foreach ($n in 'p3r-window.exe', 'p3r-cli.exe') {
    '{0}  {1}' -f (Get-FileHash (Join-Path $here "target\release\$n") -Algorithm SHA256).Hash.ToLower(), $n
}
