@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;C:\Qt\Tools\CMake_64\bin;%PATH%"
"C:\Qt\Tools\CMake_64\bin\ctest.exe" --test-dir "%~dp0..\..\build-codex-win" --output-on-failure --timeout 60
exit /b %errorlevel%
