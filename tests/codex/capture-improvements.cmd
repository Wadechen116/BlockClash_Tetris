@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
rem Layout evidence only: software rendering does not establish GPU performance.
set "QT_QUICK_BACKEND=software"
set "QML_DISABLE_DISK_CACHE=1"
set "TETRIS_BUILD=%~dp0..\..\build-codex-win"
set "TETRIS_GAME=%TETRIS_BUILD%\client\BlockClash.exe"
set "TETRIS_CAPTURES=%TETRIS_BUILD%\captures-improvements"
if "%~1"=="rhi" (
  set "QT_QUICK_BACKEND="
  set "QSG_INFO=1"
  set "TETRIS_CAPTURES=%TETRIS_BUILD%\captures-improvements-rhi"
)
"C:\Qt\Tools\CMake_64\bin\cmake.exe" --build "%TETRIS_BUILD%" --target BlockClash --parallel 4
if errorlevel 1 exit /b 1
if not exist "%TETRIS_CAPTURES%" mkdir "%TETRIS_CAPTURES%"
if "%~2"=="portrait-only" goto portraitCapture
"%TETRIS_GAME%" -platform windows --grab="%TETRIS_CAPTURES%\menu.png" --quitafter=15
if errorlevel 1 exit /b 1
"%TETRIS_GAME%" -platform windows --autostart=sprint --grabafter=5 --grab="%TETRIS_CAPTURES%\sprint.png" --quitafter=15
if errorlevel 1 exit /b 1
"%TETRIS_GAME%" -platform windows --autostart=ultra --portrait --forcetouch --grabafter=5 --grab="%TETRIS_CAPTURES%\ultra-portrait.png" --quitafter=15
if errorlevel 1 exit /b 1
"%TETRIS_GAME%" -platform windows --demo=3 --grabafter=6 --grab="%TETRIS_CAPTURES%\team3.png" --quitafter=15
if errorlevel 1 exit /b 1
"%TETRIS_GAME%" -platform windows --demo=5 --grabafter=6 --grab="%TETRIS_CAPTURES%\team5.png" --quitafter=15
if errorlevel 1 exit /b 1
:portraitCapture
"%TETRIS_GAME%" -platform windows --demo=5 --portrait --forcetouch --grabafter=6 --grab="%TETRIS_CAPTURES%\team5-portrait.png" --quitafter=15
if errorlevel 1 exit /b 1
if "%~2"=="portrait-only" exit /b 0
"%TETRIS_GAME%" -platform windows --screen=settings --portrait --grab="%TETRIS_CAPTURES%\settings-portrait.png" --quitafter=15
if errorlevel 1 exit /b 1
rem Pilot is a labelled demonstration and is excluded from the player's personal bests.
"%TETRIS_GAME%" -platform windows --autostart=sprint --autopilot --grabafter=40 --grab="%TETRIS_CAPTURES%\sprint-pilot.png" --quitafter=55
exit /b %errorlevel%
