@echo off
setlocal EnableExtensions

for %%I in ("%~dp0..") do set "ROOT=%%~fI"
cd /d "%ROOT%" || exit /b 1

set "BUILD_DIR=%ROOT%\build\sdl"
set "BUNDLE_DIR=%ROOT%\build\stage_a_bundle"
set "BUNDLE=%BUNDLE_DIR%\HMI_UI_BUNDLE.uipkg"

where cmake >nul 2>&1
if errorlevel 1 (
  echo ERROR: CMake 3.20 or newer was not found.
  exit /b 1
)

py -3 -c "import sys; raise SystemExit(0 if sys.version_info ^>= (3, 9) else 1)" >nul 2>&1
if not errorlevel 1 (
  py -3 -B tools\uipkg_tool.py build examples\customer_ui "%BUNDLE_DIR%"
  if errorlevel 1 exit /b 1
) else (
  python -c "import sys; raise SystemExit(0 if sys.version_info ^>= (3, 9) else 1)" >nul 2>&1
  if errorlevel 1 (
    echo ERROR: Python 3.9 or newer was not found. Enable py launcher or PATH.
    exit /b 1
  )
  python -B tools\uipkg_tool.py build examples\customer_ui "%BUNDLE_DIR%"
  if errorlevel 1 exit /b 1
)

cmake -S . -B "%BUILD_DIR%" -DHMI_ENABLE_SDL_PC_PORT=ON
if errorlevel 1 exit /b 1
cmake --build "%BUILD_DIR%" --config Release --parallel
if errorlevel 1 exit /b 1

set "APP=%BUILD_DIR%\Release\hmi_pc_window_sdl.exe"
if not exist "%APP%" set "APP=%BUILD_DIR%\hmi_pc_window_sdl.exe"
if not exist "%APP%" (
  echo ERROR: hmi_pc_window_sdl.exe was not produced under %BUILD_DIR%
  exit /b 1
)

"%APP%" "%BUNDLE%" %*
exit /b %errorlevel%
