# Extracts ONLY the game executables from the official ETS2 demo installer (SCS Software,
# freeware). The installer is a ZIP holding an Inno Setup installer with sibling .bin files.
# Output: demo-exe\eurotrucks2_x64.exe (and _x86.exe when present), demo-exe\fmod.dll and
# demo-exe\fmodstudio.dll (the 64-bit ones) + demo-exe\extract.log
$ErrorActionPreference = "Continue"
$out = Join-Path $env:GITHUB_WORKSPACE "demo-exe"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$log = Join-Path $out "extract.log"
function Log($m) { $l = "[" + (Get-Date -Format "HH:mm:ss") + "] " + $m; Write-Host $l; Add-Content -Path $log -Value $l }

$setup = "C:\demo-setup.exe"
if (-not (Test-Path $setup)) { Log "installer cache not restored (C:\demo-setup.exe missing)"; exit 0 }
Log ("installer: " + (Get-Item $setup).Length + " bytes")
$sz = "C:\Program Files\7-Zip\7z.exe"
& $sz x -y -o"C:\di" $setup *> "C:\7z.log"
Log ("7z exit " + $LASTEXITCODE)
Get-ChildItem "C:\di" -Recurse -File | ForEach-Object { Log ("  " + $_.FullName.Substring(5) + "  " + $_.Length) }
$inst = Get-ChildItem "C:\di" -Recurse -Filter "*.exe" | Sort-Object Length -Descending | Select-Object -First 1
if (-not $inst) { Log "no installer executable inside the archive"; exit 0 }
Log ("inner installer: " + $inst.Name)

function Collect($root) {
  $n = 0
  foreach ($e in (Get-ChildItem $root -Recurse -Filter "eurotrucks2.exe" -ErrorAction SilentlyContinue)) {
    $arch = if ($e.FullName -match "win_x86") { "x86" } else { "x64" }
    Copy-Item $e.FullName (Join-Path $out ("eurotrucks2_" + $arch + ".exe")) -Force
    Log ("found " + $e.FullName + "  " + $e.Length + " bytes")
    $n++
  }
  # the game's own 64-bit libraries (sound engine): recompiled together with the executable
  foreach ($name in @("fmod.dll", "fmodstudio.dll")) {
    foreach ($e in (Get-ChildItem $root -Recurse -Filter $name -ErrorAction SilentlyContinue)) {
      if ($e.FullName -match "win_x64") {
        Copy-Item $e.FullName (Join-Path $out $name) -Force
        Log ("found " + $e.FullName + "  " + $e.Length + " bytes")
      }
    }
  }
  return $n
}

# route A: innoextract, only the executables
try {
  Invoke-WebRequest "https://github.com/dscharrer/innoextract/releases/download/1.9/innoextract-1.9-windows.zip" -OutFile "C:\innoextract.zip"
  Expand-Archive "C:\innoextract.zip" -DestinationPath "C:\innoextract" -Force
  $ie = (Get-ChildItem "C:\innoextract" -Recurse -Filter "innoextract.exe" | Select-Object -First 1).FullName
  & $ie --version | Select-Object -First 1 | ForEach-Object { Log $_ }
  & $ie -e -s -d "C:\demo-out" -I "eurotrucks2.exe" -I "fmod.dll" -I "fmodstudio.dll" $inst.FullName *> "C:\innoextract.log"
  Log ("innoextract exit " + $LASTEXITCODE)
  Get-Content "C:\innoextract.log" -ErrorAction SilentlyContinue | Select-Object -Last 6 | ForEach-Object { Log ("  inno: " + $_) }
} catch { Log ("innoextract route failed: " + $_.Exception.Message) }
$n = Collect "C:\demo-out"

# route B: run the installer silently, with a hard timeout
if ($n -eq 0) {
  Log "route B: silent install"
  $p = Start-Process -FilePath $inst.FullName -ArgumentList '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /DIR="C:\ets2demo"' -PassThru
  if (-not $p.WaitForExit(25 * 60 * 1000)) { Log "installer timeout, killing"; Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
  Log ("installer exit " + $p.ExitCode)
  $n = Collect "C:\ets2demo"
}
Log ("executables extracted: " + $n)
Get-ChildItem $out -Include "*.exe","*.dll" -Recurse | ForEach-Object { Log ($_.Name + " sha256 " + (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower()) }
