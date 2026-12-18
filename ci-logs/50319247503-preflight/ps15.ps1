$ErrorActionPreference = 'Continue'
New-Item -ItemType Directory -Force 'C:\ets2demo' | Out-Null
try {
  Invoke-WebRequest -Uri 'https://download.eurotrucksimulator2.com/online_updater.exe' -OutFile 'C:\ets2demo\online_updater.exe' -UseBasicParsing -TimeoutSec 300
  Write-Host ('v119: updater baixado ' + (Get-Item 'C:\ets2demo\online_updater.exe').Length + ' bytes')
} catch { Write-Host ('v119: download do updater falhou: ' + $_.Exception.Message) }
python ets2-ai/ci/mitm/setup_mitm.py 2>&1 | Tee-Object -FilePath mitm-setup.log
$py = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $py) { $py = 'python' }
Start-Process -FilePath $py -ArgumentList 'ets2-ai/ci/mitm/bridge.py' -WindowStyle Hidden -RedirectStandardOutput mitm-bridge.out -RedirectStandardError mitm-bridge.err
Start-Sleep -Seconds 5
# PROVA da ponte ANTES de lancar o updater: o proprio runner pede o
# manifest via https://update.scssoft.com (hosts -> ponte -> HTTP:80)
try {
  $r = Invoke-WebRequest -Uri 'https://update.scssoft.com/ets2updater/channels/default.scsc' -UseBasicParsing -TimeoutSec 90 -SkipCertificateCheck
  [IO.File]::WriteAllBytes(("$PWD" + '\default-mitm.scsc'), $r.Content)
  Write-Host ('v119: PONTE VIVA — manifest ' + $r.Content.Length + ' bytes (HTTPS local -> HTTP:80 real)')
} catch { Write-Host ('v119: ponte respondeu errado: ' + $_.Exception.Message) }
# lanca o updater e clica nos botoes habilitados (UIA, v108-proven)
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
function Shot119($tag) {
  try {
    $bnds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $b = New-Object System.Drawing.Bitmap($bnds.Width, $bnds.Height)
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen(0, 0, 0, 0, $b.Size)
    $b.Save(("$PWD" + '\shot-mitm-' + $tag + '.jpg'), [System.Drawing.Imaging.ImageFormat]::Jpeg)
    $g.Dispose(); $b.Dispose()
  } catch { }
}
$null = Start-Process -FilePath 'C:\ets2demo\online_updater.exe' -WorkingDirectory 'C:\ets2demo' -PassThru
Start-Sleep -Seconds 12
Shot119 '01-abre'
$t0 = Get-Date
while (((Get-Date) - $t0).TotalMinutes -lt 6) {
  try {
    $upds = @(Get-Process -Name online_updater -ErrorAction SilentlyContinue)
    if ($upds.Count -eq 0) { Write-Host 'v119: updater ENCERROU sozinho'; break }
    $root = [System.Windows.Automation.AutomationElement]::RootElement
    foreach ($u in $upds) {
      $cond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, $u.Id)
      $win = $root.FindFirst([System.Windows.Automation.TreeScope]::Children, $cond)
      if ($win) {
        $btnCond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Button)
        $btns = $win.FindAll([System.Windows.Automation.TreeScope]::Descendants, $btnCond)
        foreach ($bt in $btns) {
          $nm = $bt.Current.Name
          if ($nm -match 'Continue|OK|Yes|Install|Next|Update|Start') {
            try { $bt.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke(); Write-Host ('v119: clicado ' + $nm) } catch { }
          }
        }
      }
    }
  } catch { }
  Start-Sleep -Seconds 25
}
Shot119 '02-fim'
Get-Process -Name online_updater -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 3
$exe0 = 'C:\ets2demo\bin\win_x64\eurotrucks2.exe'
$vNow = ''
try { $vNow = (Get-Item $exe0).VersionInfo.FileVersion } catch { }
Write-Host ('v119: versao do exe DEPOIS da ponte: ' + $vNow)
('mitm-versao-depois: ' + $vNow) | Out-File -FilePath ("$PWD" + '\mitm-versao.txt') -Encoding utf8
Get-ChildItem $env:TEMP -Recurse -File -ErrorAction SilentlyContinue |
  Where-Object { ($_.Name -like 'ets2_patch*') -and ($_.LastWriteTime -gt (Get-Date).AddMinutes(-20)) } |
  ForEach-Object { Copy-Item $_.FullName (("$PWD" + '\updater-mitm-' + $_.Name)) -Force -ErrorAction SilentlyContinue }
Write-Host 'v119: ponte segue VIVA para os proximos steps (hosts + processo persistem)
