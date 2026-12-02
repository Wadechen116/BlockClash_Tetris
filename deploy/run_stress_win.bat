@echo off
rem Starts a dev server (mock backend) and runs the 1000-connection stress tool against it.
rem Usage: deploy\run_stress_win.bat [connections] [queued]
setlocal
set QTDIR=C:\Qt\6.5.1\mingw_64
set PATH=%QTDIR%\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%
set B=%~dp0..\build-server-win\server
set N=%1
if "%N%"=="" set N=1000
set Q=%2
if "%BC_RAMP%"=="" set BC_RAMP=100
if "%Q%"=="" set Q=200
start "bcstress" /b "%B%\blockclash-server.exe" --dev --nest-mock --port 7690 --ops-port 7691 --max-connections-per-ip 100000 --log-level warn --spool-dir "%TEMP%\bc_stress_spool" 2> "%~dp0..\build-server-win\stress_server.log"
ping -n 3 127.0.0.1 > nul
"%B%\blockclash-stress.exe" --url ws://127.0.0.1:7690 --connections %N% --ramp %BC_RAMP% --duration 30 --rate 1 --queue %Q%
set RC=%errorlevel%
curl -s http://127.0.0.1:7691/metrics > "%~dp0..\build-server-win\stress_metrics.txt"
taskkill /im blockclash-server.exe /f > nul
endlocal & exit /b %RC%
