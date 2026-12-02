@echo off
setlocal
"C:\Program Files\nodejs\node.exe" "%~dp0host.cjs"
exit /b %errorlevel%
