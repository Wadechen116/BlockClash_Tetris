@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
set "QT_QUICK_BACKEND="
set "QML_DISABLE_DISK_CACHE=1"
set "QT_FORCE_STDERR_LOGGING=1"
set "TETRIS_BUILD=%~dp0..\..\build-codex-win"
if not exist "%TETRIS_BUILD%\captures-wallet" mkdir "%TETRIS_BUILD%\captures-wallet"
"%TETRIS_BUILD%\client\BlockClash.exe" -platform windows --screen=shop --portrait --grabafter=3 --grab="%TETRIS_BUILD%\captures-wallet\shop-offline.png" --quitafter=10
exit /b %errorlevel%
