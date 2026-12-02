@echo off
setlocal
set "PATH=C:\Qt\6.5.1\mingw_64\bin;C:\Qt\Tools\mingw1120_64\bin;%PATH%"
set "TETRIS_BUILD=%~dp0..\..\build-codex-win"
"%TETRIS_BUILD%\client\bc_client_tests.exe" urlPolicy netMalformed feedbackWav onlineRollbackMatchesReference channelRejectsReplayAndTamper ticketVerification -o "%TETRIS_BUILD%\native-unit.txt,txt" -v1
exit /b %errorlevel%
