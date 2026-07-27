@echo off
setlocal EnableExtensions
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
cd /d "%ROOT%" || exit /b 1
py -3 -c "import sys; raise SystemExit(0 if sys.version_info >= (3, 9) else 1)" >nul 2>&1
if not errorlevel 1 (
  py -3 -B tools\hmi_studio\server.py %*
  exit /b %errorlevel%
)
python -c "import sys; raise SystemExit(0 if sys.version_info >= (3, 9) else 1)" >nul 2>&1
if errorlevel 1 (
  echo ERROR: Python 3.9 or newer was not found.
  exit /b 1
)
python -B tools\hmi_studio\server.py %*
exit /b %errorlevel%
