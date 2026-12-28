# pack.ps1: the folder people unpack, and the archive of it. Everything has to be built already (build.ps1, compiler/build.sh, translator/build.ps1, the runtime).
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$here = $PSScriptRoot
$out = Join-Path $here 'out'
$to = Join-Path $out '0x1A-P3R'
# the locked headers in port/seals.txt fit one runtime only
foreach ($n in 'runtime.nso', 'runtime.npdm') {
    $sum = (Get-FileHash "$here\port\$n" -Algorithm SHA256).Hash.ToLower()
    if (-not (Select-String -Path "$here\port\seals.txt" -SimpleMatch "# $n $sum" -Quiet)) { throw "port/seals.txt was made for another $n than this one ($sum)" }
}
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory -Force $to, "$to\bin" | Out-Null
Copy-Item "$here\target\release\p3r-window.exe" "$to\0x1A-P3R.exe"
Copy-Item "$here\target\release\p3r-cli.exe" $to
Copy-Item "$here\bin\translate.exe", "$here\bin\uam.exe" "$to\bin"
Copy-Item -Recurse "$here\port" "$to\port"
Copy-Item -Recurse "$here\licences" "$to\licences"
Copy-Item "$here\LICENSE" "$to\licences\0x1A-P3R (GPL-2.0).txt"
Copy-Item "$here\docs\README.txt" $to
# the archive: names in order, one date for all, so that the same files give the same archive
$zip = "$out\0x1A-P3R.zip"
$when = [DateTimeOffset]::new(2026, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
$a = [IO.Compression.ZipFile]::Open($zip, 'Create')
$files = Get-ChildItem -Recurse -File $to | ForEach-Object { $_.FullName.Substring($out.Length + 1).Replace('\', '/') }
[Array]::Sort($files, [StringComparer]::Ordinal)
foreach ($f in $files) {
    $e = $a.CreateEntry($f, 'Optimal')
    $e.LastWriteTime = $when
    $s = $e.Open()
    $b = [IO.File]::ReadAllBytes((Join-Path $out $f))
    $s.Write($b, 0, $b.Length)
    $s.Dispose()
}
$a.Dispose()
$list = @("$zip") + @('0x1A-P3R.exe', 'p3r-cli.exe', 'bin\translate.exe', 'bin\uam.exe', 'port\runtime.nso' | ForEach-Object { Join-Path $to $_ })
$sums = $list | ForEach-Object { '{0}  {1}' -f (Get-FileHash $_ -Algorithm SHA256).Hash.ToLower(), $_.Substring($out.Length + 1).Replace('\', '/') }
[IO.File]::WriteAllText("$out\SHA256SUMS.txt", ($sums -join "`n") + "`n")
$sums
'{0:N1} MB' -f ((Get-Item $zip).Length / 1MB)
