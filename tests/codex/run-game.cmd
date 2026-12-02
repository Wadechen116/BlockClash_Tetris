@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
set "TETRIS_SOURCE=%~dp0..\.."
set "TETRIS_GAME=%TETRIS_SOURCE%\build-codex-win\client\BlockClash.exe"
if not exist "%TETRIS_GAME%" (
  echo Native game build is missing. Run tests\codex\build-native.cmd first.
  exit /b 1
)
start "" /D "%TETRIS_SOURCE%" "%TETRIS_GAME%" %*
