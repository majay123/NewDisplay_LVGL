@echo off
setlocal
cd /d "%~dp0\.."
set "APP=build\desktop\windows\win-x64\MassageChairHMIStudio.exe"
if not exist "%APP%" call scripts\build_hmi_studio_desktop_windows.bat win-x64
if errorlevel 1 exit /b 1
start "" "%APP%"
endlocal
