@echo off
cd /d "%~dp0"
if "%~1"=="" (
    start "" "%~dp0vlemu.exe" -vl70m
    exit /b 0
)
set "EXT=%~x1"
if /i "%EXT%"==".mid" (
    start "" "%~dp0vlemu.exe" -vl70m --midi="%~1"
    exit /b 0
)
if /i "%EXT%"==".midi" (
    start "" "%~dp0vlemu.exe" -vl70m --midi="%~1"
    exit /b 0
)
"%~dp0vlemu.exe" -vl70m %*
