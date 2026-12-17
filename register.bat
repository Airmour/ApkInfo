@echo off
setlocal
set DLL=%~dp0bin\ApkThumb.dll
if not exist "%DLL%" (
  echo [!] %DLL% not found. Build first.
  exit /b 1
)
regsvr32 /s "%DLL%"
if errorlevel 1 (
  echo [!] regsvr32 failed.
  exit /b 1
)
echo [OK] Shell extension registered for the current user.
echo      Then run ApkInfo.exe -^> Tools -^> Register APK association.
