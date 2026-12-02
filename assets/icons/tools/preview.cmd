@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;%PATH%"
set "TETRIS_ICON_ROOT=%~dp0.."
set "TETRIS_PREVIEW_BUILD=%~dp0..\..\..\build-codex-icons"
"C:\Qt\Tools\CMake_64\bin\cmake.exe" -S "%~dp0." -B "%TETRIS_PREVIEW_BUILD%" -G Ninja -DCMAKE_MAKE_PROGRAM=C:/Qt/Tools/Ninja/ninja.exe -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1120_64/bin/g++.exe -DCMAKE_PREFIX_PATH=C:/Qt/6.5.1/mingw_64
if errorlevel 1 exit /b 1
"C:\Qt\Tools\CMake_64\bin\cmake.exe" --build "%TETRIS_PREVIEW_BUILD%" --parallel 4
if errorlevel 1 exit /b 1
"%TETRIS_PREVIEW_BUILD%\icon_preview.exe" -platform windows "%TETRIS_ICON_ROOT%" "%TETRIS_ICON_ROOT%\preview"
exit /b %errorlevel%
