@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
set "QT_QUICK_BACKEND=software"
set "QML_DISABLE_DISK_CACHE=1"
set "TETRIS_BUILD=%~dp0..\..\build-codex-win"
set "TETRIS_PLATFORM=offscreen"
if "%~1"=="windows" set "TETRIS_PLATFORM=windows"
set "TETRIS_CAPTURES=%TETRIS_BUILD%\captures-%TETRIS_PLATFORM%"
if not exist "%TETRIS_CAPTURES%" mkdir "%TETRIS_CAPTURES%"
"%TETRIS_BUILD%\client\BlockClash.exe" -platform %TETRIS_PLATFORM% --grab="%TETRIS_CAPTURES%\menu.png"
if errorlevel 1 exit /b 1
"%TETRIS_BUILD%\client\BlockClash.exe" -platform %TETRIS_PLATFORM% --portrait --grab="%TETRIS_CAPTURES%\menu-portrait.png"
if errorlevel 1 exit /b 1
"%TETRIS_BUILD%\client\BlockClash.exe" -platform %TETRIS_PLATFORM% --autostart=solo --grab="%TETRIS_CAPTURES%\solo.png"
exit /b %errorlevel%
