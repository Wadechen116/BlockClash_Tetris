@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
set "TETRIS_SOURCE=%~dp0..\.."
set "TETRIS_ADMIN=%TETRIS_SOURCE%\build-codex-admin-live\TetrisAdmin.exe"
if not exist "%TETRIS_ADMIN%" (
  echo Native administration build is missing. Run tests\codex\build-admin-live.cmd first.
  exit /b 1
)
start "" /D "%TETRIS_SOURCE%" "%TETRIS_ADMIN%"
