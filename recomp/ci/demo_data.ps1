# Extracts the game data archives from the official ETS2 demo installer (SCS Software,
# freeware) into demo-data\ so the recompiled executable has something to load. The data
# stays on the runner and in the Actions cache; only the list of file names and sizes is
# published. The repository cache is limited, so only $env:DATA_BUDGET_MB of files is kept:
# small files first, the rest is listed as "left out".
$ErrorActionPreference = "Continue"
$out = Join-Path $env:GITHUB_WORKSPACE "demo-data"
$rep = Join-Path $env:GITHUB_WORKSPACE "demo-data-report"
New-Item -ItemType Directory -Force -Path $out, $rep | Out-Null
$log = Join-Path $rep "data.log"
function Log($m) { $l = "[" + (Get-Date -Format "HH:mm:ss") + "] " + $m; Write-Host $l; Add-Content -Path $log -Value $l }

$setup = "C:\demo-setup.exe"
if (-not (Test-Path $setup)) { Log "installer cache not restored (C:\demo-setup.exe missing)"; exit 0 }
Log ("installer: " + (Get-Item $setup).Length + " bytes")
& "C:\Program Files\7-Zip\7z.exe" x -y -o"C:\di" $setup *> "C:\7z.log"
Log ("7z exit " + $LASTEXITCODE)
Remove-Item $setup -Force
$inst = Get-ChildItem "C:\di" -Recurse -Filter "*.exe" | Sort-Object Length -Descending | Select-Object -First 1
if (-not $inst) { Log "no installer executable inside the archive"; exit 0 }
Invoke-WebRequest "https://github.com/dscharrer/innoextract/releases/download/1.9/innoextract-1.9-windows.zip" -OutFile "C:\innoextract.zip"
Expand-Archive "C:\innoextract.zip" -DestinationPath "C:\innoextract" -Force
$ie = (Get-ChildItem "C:\innoextract" -Recurse -Filter "innoextract.exe" | Select-Object -First 1).FullName
& $ie -e -s -d "C:\demo-all" $inst.FullName *> "C:\innoextract.log"
Log ("innoextract exit " + $LASTEXITCODE)
Get-Content "C:\innoextract.log" -ErrorAction SilentlyContinue | Select-Object -Last 4 | ForEach-Object { Log ("  inno: " + $_) }
$app = "C:\demo-all\app"
if (-not (Test-Path $app)) { Log "no app directory after extraction"; Get-ChildItem "C:\demo-all" | ForEach-Object { Log ("  " + $_.Name) }; exit 0 }

$files = Get-ChildItem $app -Recurse -File | Sort-Object Length
$total = ($files | Measure-Object Length -Sum).Sum
Log ("files in the installed game: " + $files.Count + ", " + [math]::Round($total / 1MB) + " MiB")
$budget = [int64]$env:DATA_BUDGET_MB * 1MB
$used = [int64]0; $kept = 0
$list = Join-Path $rep "data-files.txt"
foreach ($f in $files) {
  $rel = $f.FullName.Substring($app.Length + 1)
  $skip = ($rel -match "^bin\\") -or ($rel -match "\.exe$") -or ($rel -match "^unins")
  if (-not $skip -and ($used + $f.Length) -le $budget) {
    $dst = Join-Path $out $rel
    New-Item -ItemType Directory -Force -Path (Split-Path $dst) | Out-Null
    Move-Item $f.FullName $dst -Force
    $used += $f.Length; $kept++
    Add-Content -Path $list -Value ("kept      {0,12}  {1}" -f $f.Length, $rel)
  } else {
    Add-Content -Path $list -Value ("left out  {0,12}  {1}" -f $f.Length, $rel)
  }
}
Log ("kept " + $kept + " files, " + [math]::Round($used / 1MB) + " MiB of a " + $env:DATA_BUDGET_MB + " MiB budget")
