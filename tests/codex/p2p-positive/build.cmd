@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;C:\Qt\Tools\Ninja;%PATH%"
cmake -S "%~dp0." -B "%~dp0..\..\..\build-codex-positive" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=C:/Qt/6.5.1/mingw_64 -DFETCHCONTENT_SOURCE_DIR_BC_LIBSODIUM=C:/Users/user/swork/Tetris/build-claude-server-win/_deps/bc_libsodium-src
if errorlevel 1 exit /b 1
cmake --build "%~dp0..\..\..\build-codex-positive" --target bc-positive-replay -j 4
exit /b %errorlevel%
