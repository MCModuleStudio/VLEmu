@echo off
cd /d "%~dp0"
if "%~1"=="" (
    start "" "%~dp0vlemu.exe" -vl1
    exit /b 0
)
set "EXT=%~x1"
if /i "%EXT%"==".mid" (
    start "" "%~dp0vlemu.exe" -vl1 --midi="%~1"
    exit /b 0
)
if /i "%EXT%"==".midi" (
    start "" "%~dp0vlemu.exe" -vl1 --midi="%~1"
    exit /b 0
)
"%~dp0vlemu.exe" -vl1 %*
