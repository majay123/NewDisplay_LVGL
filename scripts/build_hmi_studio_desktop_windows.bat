@echo off
setlocal
cd /d "%~dp0\.."
set "RID=%~1"
if "%RID%"=="" set "RID=win-x64"
where dotnet >nul 2>nul
if errorlevel 1 (
  echo ERROR: .NET 8 SDK is required.
  exit /b 2
)
set "OUT=build\desktop\windows\%RID%"
dotnet publish apps\hmi_studio_desktop\windows\MassageChairHMIStudio.csproj -c Release -r %RID% --self-contained false -p:PublishSingleFile=true -o "%OUT%"
if errorlevel 1 exit /b 1
"%OUT%\MassageChairHMIStudio.exe" --self-test
if errorlevel 1 (
  echo ERROR: desktop self-test failed. Install Python 3.9+ or set HMI_STUDIO_PYTHON.
  exit /b 1
)
echo Windows desktop app: %CD%\%OUT%\MassageChairHMIStudio.exe
endlocal
