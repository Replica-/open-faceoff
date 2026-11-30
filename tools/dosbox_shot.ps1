# Run the original FACE OFF! in DOSBox Staging and capture its window at given times.
# usage: powershell -ExecutionPolicy Bypass -File tools/dosbox_shot.ps1 -Times 3,8,15 -Out build/shots/dosbox/x [-Autotype "space enter"]
# Needs the game copied to build/dosbox/FACEOFF and build/dosbox/faceoff.conf (see docs/testing.md).
# The config pins the window at (40,40) with a 960x720 client area; this grabs that screen region,
# so keep the window visible while it runs.
param(
  [double[]]$Times = @(5),
  [string]$Out = "build/shots/dosbox",
  [string]$Autotype = ""
)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
$root = Split-Path -Parent $PSScriptRoot
$conf = Join-Path $root "build/dosbox/faceoff.conf"
$outDir = Join-Path $root $Out
New-Item -ItemType Directory -Force $outDir | Out-Null
$dbArgs = @("-conf", "`"$conf`"", "-noprimaryconf", "-nolocalconf")
if ($Autotype) { $dbArgs += @("-c", "`"AUTOTYPE -w 3 -p 0.5 $Autotype`"") }
$p = Start-Process -FilePath "C:\msys64\ucrt64\bin\dosbox.exe" -ArgumentList $dbArgs -PassThru
$start = Get-Date
try {
  foreach ($t in ($Times | Sort-Object)) {
    while (((Get-Date) - $start).TotalSeconds -lt $t) { Start-Sleep -Milliseconds 20 }
    $bmp = New-Object System.Drawing.Bitmap 1000, 800
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen(30, 20, 0, 0, $bmp.Size)
    $file = Join-Path $outDir ("t{0:000.0}.png" -f $t)
    $bmp.Save($file, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    Write-Output "t=$t -> $file"
  }
} finally {
  if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
}
