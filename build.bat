@echo off
setlocal
where msbuild >nul 2>nul
if errorlevel 1 (
  echo.
  echo [!] msbuild not found in PATH.
  echo     Run this script from a "Developer Command Prompt for VS 2022",
  echo     or use CMake: cmake -B build -A x64 ^&^& cmake --build build --config Release
  echo.
  exit /b 1
)
msbuild "%~dp0ApkInfo.sln" /p:Configuration=Release /p:Platform=x64 /m /nologo
if errorlevel 1 exit /b 1
echo.
echo [OK] Output: %~dp0bin\ApkInfo.exe  and  ApkThumb.dll
