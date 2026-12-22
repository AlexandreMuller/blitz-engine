@echo off
setlocal
set "GIT_CONFIG_COUNT="
set "GIT_CONFIG_KEY_0="
set "GIT_CONFIG_VALUE_0="
set "GIT_CONFIG_KEY_1="
set "GIT_CONFIG_VALUE_1="
set MSBUILD="K:\Arquivos de Programas\Microsoft Visual Studio\2022\MSBuild\Current\Bin\MSBuild.exe"
set SLN="K:\Blitz-Engine\build_windows_Release_x64_vc17_Release\BlitzEngine.sln"
set LOG="K:\Blitz-Engine\blitz-engine\blitz_build.log"
set HOSTX64=-p:VC_ExecutablePath_x86_x64="K:\Arquivos de Programas\Microsoft Visual Studio\2022\VC\Tools\MSVC\14.44.35207\bin\HostX64\x64"

:retry
echo === tentativa %DATE% %TIME% === >> %LOG%
taskkill /F /IM mspdbsrv.exe >nul 2>&1
%MSBUILD% %SLN% -p:Configuration=Release -p:Platform=x64 -m %HOSTX64% -fl -flp:logfile=%LOG%;verbosity=minimal
if errorlevel 1 (
  echo === retomando apos falha %DATE% %TIME% === >> %LOG%
  timeout /t 10 >nul
  goto retry
)
echo === BUILD CONCLUIDO %DATE% %TIME% === >> %LOG%
