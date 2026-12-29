@echo off
rem Builds vlemu.exe and collects it with the launchers in the dist folder.
rem Set MSYS2_ROOT if MSYS2 is not in its default folder. "build.bat nopause" does not wait for a key.
setlocal
cd /d "%~dp0"

if not defined MSYS2_ROOT set "MSYS2_ROOT=%SystemDrive%\msys64"
if exist "%MSYS2_ROOT%\ucrt64\bin\gcc.exe" set "PATH=%MSYS2_ROOT%\ucrt64\bin;%PATH%"

for %%T in (gcc cmake ninja) do (
    where %%T >nul 2>nul || (
        echo %%T was not found. See "Build" in README.md.
        goto fail
    )
)

cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=gcc || goto fail
cmake --build build || goto fail
cmake --install build --prefix dist || goto fail

echo.
echo Done: %~dp0dist\vlemu.exe
echo Put the ROM files in dist\roms\vl70 and dist\roms\vl1, then start VL70-m.bat or VL1.bat in dist.
if /i not "%~1"=="nopause" pause
exit /b 0

:fail
echo.
echo Build failed.
if /i not "%~1"=="nopause" pause
exit /b 1
