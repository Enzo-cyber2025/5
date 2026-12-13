$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'RostoMouse.csproj'
$out = Join-Path $PSScriptRoot 'dist\win-x64'

Write-Host 'Publicando RostoMouse para Windows x64 (arquivo único)...' -ForegroundColor Cyan
dotnet publish $project -c Release -r win-x64 --self-contained true `
  -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
  -p:EnableCompressionInSingleFile=true -p:DebugType=None -p:DebugSymbols=false `
  -o $out
if ($LASTEXITCODE -ne 0) { throw 'A publicação falhou. Instale o .NET 8 SDK e tente novamente.' }
Write-Host "Pronto: $out\RostoMouse.exe" -ForegroundColor Green
