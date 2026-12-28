# translator/build.ps1: the shader translator as one program of machine code. Into bin/translate.exe.
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
# the linker is looked for with Microsoft's own finder, which stands here
$path = $env:PATH
$env:PATH = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;" + (($env:PATH -split ';' | Where-Object { $_ -and $_ -notmatch '\\Git\\|msys' }) -join ';')
Push-Location $here
$ErrorActionPreference = 'Continue'
dotnet publish translate.csproj -r win-x64 -c Release -o out --nologo -v quiet
$ok = $LASTEXITCODE
Pop-Location
$env:PATH = $path
if ($ok -ne 0) { exit $ok }
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force (Join-Path $here '..\bin') | Out-Null
Copy-Item (Join-Path $here 'out\translate.exe') (Join-Path $here '..\bin\translate.exe') -Force
Get-FileHash (Join-Path $here '..\bin\translate.exe') -Algorithm SHA256 | ForEach-Object { '{0}  translate.exe' -f $_.Hash.ToLower() }
