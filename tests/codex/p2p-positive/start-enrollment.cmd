@echo off
setlocal
set "BC_AB_P2P_ENROLLMENT=1"
set "BC_AB_REPLAY_ARTIFACT="
set "BC_AB_SMOKE_PORT=17834"
set "BC_AB_SMOKE_TTL_SECONDS=300"
"C:\Program Files\nodejs\node.exe" "%~dp0..\ab-smoke\host.cjs"
exit /b %errorlevel%
