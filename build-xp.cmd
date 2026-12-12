@echo off
setlocal
cd /d "%~dp0"
cmake -S . -B build-xp -G "Visual Studio 17 2022" -A Win32 -T v141_xp -DFEATHER_XP=ON -DFEATHER_STATIC_RUNTIME=ON -DFEATHER_BUILD_TESTS=OFF
if errorlevel 1 exit /b 1
cmake --build build-xp --config Release --target feather
if errorlevel 1 exit /b 1
echo.
echo Built build-xp\Release\Feather.exe
endlocal