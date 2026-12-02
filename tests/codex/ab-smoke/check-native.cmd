@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
set "BC_AB_NEST_URL=http://127.0.0.1:17832"
set "BC_AB_NEST_KEY=ab-smoke-worker-key-not-for-production-20261202"
set "BC_AB_PLAYERS=11111111-1111-4111-8111-111111111111,22222222-2222-4222-8222-222222222222"
set "BC_AB_ITEM_SKU=item_slow"
set "BC_AB_P2P=1"
"C:\Program Files\nodejs\node.exe" "%~dp0preflight.cjs"
if errorlevel 1 exit /b 1
"%~dp0..\..\..\build-claude-server-win\tests\server\tst_nest_live_ab.exe" -o "%~dp0..\..\..\build-codex-core\ab-loopback-native-tests.txt,txt" -v1
exit /b %errorlevel%
