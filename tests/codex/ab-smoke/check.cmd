@echo off
setlocal
"C:\Program Files\nodejs\node.exe" "%~dp0check-http.cjs"
exit /b %errorlevel%
