@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;%PATH%"
set "TETRIS_SOURCE=%~dp0..\.."
set "TETRIS_BUILD=%TETRIS_SOURCE%\build-codex-win"
"C:\Qt\Tools\CMake_64\bin\cmake.exe" -S "%TETRIS_SOURCE%" -B "%TETRIS_BUILD%" -G Ninja -DCMAKE_MAKE_PROGRAM=C:/Qt/Tools/Ninja/ninja.exe -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1120_64/bin/g++.exe -DCMAKE_PREFIX_PATH=C:/Qt/6.5.1/mingw_64 -DCMAKE_BUILD_TYPE=Debug -DBC_BUILD_CLIENT=ON -DBC_BUILD_SERVER=OFF -DBC_BUILD_TESTS=ON
if errorlevel 1 exit /b 1
"C:\Qt\Tools\CMake_64\bin\cmake.exe" --build "%TETRIS_BUILD%" --parallel 4
if errorlevel 1 exit /b 1
"C:\Qt\Tools\CMake_64\bin\ctest.exe" --test-dir "%TETRIS_BUILD%" --output-on-failure
exit /b %errorlevel%
