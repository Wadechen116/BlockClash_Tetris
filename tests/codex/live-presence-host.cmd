@echo off
setlocal
"C:\Program Files\nodejs\node.exe" "%~dp0live-presence-host.cjs"
exit /b %errorlevel%
