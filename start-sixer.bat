@echo off
setlocal
cd /d "%~dp0"

set "PATH=C:\msys64\ucrt64\bin;C:\msys64\usr\bin;%PATH%"

where cmake >nul 2>nul
if errorlevel 1 (
  echo CMake was not found. Install CMake and make sure it is on PATH.
  pause
  exit /b 1
)

where node >nul 2>nul
if errorlevel 1 (
  echo Node.js was not found. Install Node.js and make sure it is on PATH.
  pause
  exit /b 1
)

if not exist "build2\build.ninja" (
  echo The build2 Ninja directory is missing. Configure it first with CMake.
  pause
  exit /b 1
)

cmake --build build2 --target sixer_rpc
if errorlevel 1 (
  echo Failed to build sixer_rpc.
  pause
  exit /b 1
)

set "SIXER_RPC=%CD%\build2\sixer_rpc.exe"
set "SIXER_GUI_PORT=4173"
:check_port
netstat -ano | findstr /R /C:":%SIXER_GUI_PORT% .*LISTENING" >nul
if not errorlevel 1 (
  set /a SIXER_GUI_PORT+=1
  goto check_port
)
start "" "http://127.0.0.1:%SIXER_GUI_PORT%"
node "src\gui\server.mjs"

if errorlevel 1 (
  echo Sixer stopped with an error.
  pause
  exit /b 1
)

endlocal
