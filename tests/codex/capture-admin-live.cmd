@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
set "QT_QUICK_BACKEND="
set "QML_DISABLE_DISK_CACHE=1"
set "QT_FORCE_STDERR_LOGGING=1"
set "TETRIS_BUILD=%~dp0..\..\build-codex-admin-live"
if not exist "%TETRIS_BUILD%\captures" mkdir "%TETRIS_BUILD%\captures"
"%TETRIS_BUILD%\TetrisAdmin.exe" -platform windows --grab="%TETRIS_BUILD%\captures\overview-offline.png"
exit /b %errorlevel%
