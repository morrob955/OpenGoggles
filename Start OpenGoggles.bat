@echo off
rem OpenGoggles one-click installer - double-click, plug in the goggles, done.
rem Installs persistent root + the OpenGoggles analog stack (based on AnalG3N).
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

rem Quote a real exe path so spaces survive; keep "py -3" as two bare tokens.
set "PYQ=%PYEXE%"
if exist "%PYEXE%" set "PYQ="%PYEXE%""

set "INSTDIR=%~dp0analog_bundle\analg3n-src\installer"
if not exist "%INSTDIR%\installer.py" (
  echo installer.py was not found under analog_bundle\analg3n-src\installer.
  echo The OpenGoggles folder looks incomplete - re-copy it from the source.
  pause
  exit /b 1
)

rem pyusb is only needed for first contact (goggles in DUML/USB mode before
rem ADB is up). Bootstrap a local venv instead of touching the system Python.
%PYQ% -c "import usb.core" >nul 2>nul
if errorlevel 1 (
  echo First run: setting up pyusb for DUML first contact - one time, about 30 s...
  if not exist "%INSTDIR%\.venv\Scripts\python.exe" %PYQ% -m venv "%INSTDIR%\.venv"
  if exist "%INSTDIR%\.venv\Scripts\python.exe" (
    "%INSTDIR%\.venv\Scripts\python.exe" -m pip install --quiet --disable-pip-version-check pyusb
    if not errorlevel 1 set "PYQ="%INSTDIR%\.venv\Scripts\python.exe""
  )
)
%PYQ% -c "import usb.core" >nul 2>nul
if errorlevel 1 (
  echo [WARN] pyusb is not available, so DUML first contact is disabled.
  echo [WARN] If the goggles already have ADB enabled the install still works;
  echo [WARN] otherwise run "pip install pyusb" and start this file again.
)

rem Bundled adb first so machines without platform-tools still work.
set "PATH=%INSTDIR%\platform-tools;%PATH%"

echo.
echo OpenGoggles one-click install - connect the goggles by USB-C when prompted.
echo.
%PYQ% "%INSTDIR%\installer.py" --yes %*
if errorlevel 1 (
  echo.
  echo The installer stopped with an error - the reason is printed above.
  pause
  exit /b 1
)
echo.
echo OpenGoggles installed. Power-cycle the goggles to boot into it.
pause