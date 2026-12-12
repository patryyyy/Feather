@echo off
setlocal
cd /d "%~dp0"
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32 -DFEATHER_XP=OFF -DFEATHER_BUILD_TESTS=ON
if errorlevel 1 exit /b 1
cmake --build build --config Release --target feather feather_tests
if errorlevel 1 exit /b 1
echo.
echo Built build\Release\Feather.exe
endlocal