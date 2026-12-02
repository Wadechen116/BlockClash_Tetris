@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
set "QT_QUICK_BACKEND="
set "QML_DISABLE_DISK_CACHE=1"
set "TETRIS_BUILD=%~dp0..\..\build-codex-win"
set "TETRIS_CAPTURE=%TETRIS_BUILD%\captures-improvements-rhi"
if not exist "%TETRIS_CAPTURE%" mkdir "%TETRIS_CAPTURE%"
"%TETRIS_BUILD%\client\BlockClash.exe" -platform windows --autostart=sprint --autopilot --grabafter=40 --grab="%TETRIS_CAPTURE%\sprint-pilot.png" --quitafter=55
exit /b %errorlevel%
