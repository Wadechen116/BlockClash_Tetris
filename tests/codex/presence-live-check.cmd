@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
rem Public credentials of live-presence-host.cjs only. Never reuse for a deployment.
set "BC_LIVE_NEST_URL=http://127.0.0.1:17831"
set "BC_LIVE_NEST_KEY=presence-smoke-worker-key-not-for-production-20261202"
set "BC_LIVE_ADMIN_KEY=presence-smoke-admin-key-not-for-production-20261202"
set "QT_QPA_PLATFORM=offscreen"
set "TETRIS_SERVER_BUILD=%~dp0..\..\build-claude-server-win"
if not "%~1"=="" set "TETRIS_SERVER_BUILD=%~1"
"%TETRIS_SERVER_BUILD%\tests\server\tst_nest_http.exe" presenceLiveBackend -o "%TETRIS_SERVER_BUILD%\presence-live-codex.txt,txt" -v1
exit /b %errorlevel%
