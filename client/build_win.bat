@echo off
rem BlockClash Windows build (Qt 6.5.1 MinGW). Run from anywhere; ASCII paths only.
setlocal
set QTDIR=C:\Qt\6.5.1\mingw_64
set PATH=%QTDIR%\bin;C:\Qt\Tools\mingw1120_64\bin;C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;%PATH%
set SRC=%~dp0..
set BUILD=%SRC%\build-win
cmake -S "%SRC%" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_PREFIX_PATH=%QTDIR% -DBC_BUILD_SERVER=OFF -DBC_WERROR=ON
if errorlevel 1 exit /b 1
cmake --build "%BUILD%" --parallel
if errorlevel 1 exit /b 1
ctest --test-dir "%BUILD%" --output-on-failure
if errorlevel 1 exit /b 1
echo BUILD_OK
endlocal
