@echo off
rem F1 3GHz (UE6) — compila C++ e empacota o .exe de Windows.
rem Uso: defina UE6_DIR para a pasta de instalação da UE6 e rode daqui:
rem   set UE6_DIR=C:\Program Files\Epic Games\UE_6.0
rem   package_windows.bat
setlocal
if not defined UE6_DIR (
  echo [ERRO] Defina UE6_DIR, ex.: set UE6_DIR=C:\Program Files\Epic Games\UE_6.0
  exit /b 1
)
set PROJ=%~dp0F1_3GHz.uproject
echo [1/2] Compilando modulo C++...
"%UE6_DIR%\Engine\Binaries\DotNET\UnrealBuildTool\UnrealBuildTool.exe" F1_3GHz Win64 Development -Project="%PROJ%" -WaitMutex -NoHotReload
if errorlevel 1 exit /b 1
echo [2/2] BuildCookRun (Windows .exe)...
call "%UE6_DIR%\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun -project="%PROJ%" -platform=Win64 -clientconfig=Development -build -cook -pak -stage -archive -archivedirectory="%~dp0Build\F1_3GHz_Win64"
echo.
echo Pronto: veja em Build\F1_3GHz_Win64\
pause
