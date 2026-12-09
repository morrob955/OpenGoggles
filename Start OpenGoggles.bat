@echo off
rem OpenGoggles launcher - double-click to run the GUI.
rem Works from anywhere: %~dp0 is this file's folder.
cd /d "%~dp0"

rem Resolve a REAL python3: per-user and machine installs first, then PATH.
rem The Microsoft Store stub on PATH answers "python" with an error, so PATH
rem candidates are verified with a no-op import before being committed to.
set "PYEXE="
for /d %%d in ("%LOCALAPPDATA%\Programs\Python\Python3*") do if exist "%%d\python.exe" set "PYEXE=%%d\python.exe"
if not defined PYEXE for /d %%d in ("C:\Python3*") do if exist "%%d\python.exe" set "PYEXE=%%d\python.exe"
if not defined PYEXE for /d %%d in ("%ProgramFiles%\Python3*") do if exist "%%d\python.exe" set "PYEXE=%%d\python.exe"
if not defined PYEXE (
  python -c "pass" >nul 2>nul
  if not errorlevel 1 set "PYEXE=python"
)
if not defined PYEXE (
  py -3 -c "pass" >nul 2>nul
  if not errorlevel 1 set "PYEXE=py -3"
)
if not defined PYEXE (
  echo Python 3 was not found on this PC.
  echo Install it from https://www.python.org/downloads/ and tick
  echo "Add python.exe to PATH", then run this file again.
  pause
  exit /b 1
)

%PYEXE% app\goggles_gui.py
if not errorlevel 1 goto :eof
echo.
echo The GUI exited with an error - the reason is printed above.
echo First-time setup is usually just:
echo   pip install pyusb pywebview
pause
exit /b 1