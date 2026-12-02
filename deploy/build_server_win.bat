@echo off
rem BlockClash server Windows build + tests (Qt 6.5.1 MinGW). ASCII only.
rem Usage: deploy\build_server_win.bat            (configure, build, ctest)
setlocal
set QTDIR=C:\Qt\6.5.1\mingw_64
set PATH=%QTDIR%\bin;C:\Qt\Tools\mingw1120_64\bin;C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;C:\Qt\Tools\OpenSSL\Win_x64\bin;%PATH%
set SRC=%~dp0..
set BUILD=%SRC%\build-server-win
cmake -S "%SRC%" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_PREFIX_PATH=%QTDIR% -DBC_BUILD_CLIENT=OFF -DBC_BUILD_SERVER=ON -DBC_BUILD_TESTS=ON %BC_EXTRA_CMAKE_ARGS%
if errorlevel 1 exit /b 1
cmake --build "%BUILD%" --parallel
if errorlevel 1 exit /b 1
ctest --test-dir "%BUILD%" --output-on-failure
if errorlevel 1 exit /b 1
echo BUILD_OK
endlocal
