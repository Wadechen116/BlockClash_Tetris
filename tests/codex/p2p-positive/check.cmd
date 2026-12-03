@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
"C:\Program Files\nodejs\node.exe" "%~dp0check.cjs" "%~dp0..\..\..\build-codex-positive\bc-positive-replay.exe" %*
exit /b %errorlevel%
