@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "VT_BUNDLE=%~dp0V Takt.vst3"
set "VT_TARGET=%CommonProgramFiles%\VST3\V Takt.vst3"
set "VT_APP=%ProgramFiles%\V Takt"
set "VT_BANK=%VT_APP%\Bank"
set "VT_CONFIG=%LOCALAPPDATA%\V Takt"
if exist F:\NUL set "VT_BANK=F:\V Takt\Content\Bank"
if not exist "%VT_BUNDLE%\Contents\x86_64-win\V Takt.vst3" (
  echo Extract the entire archive before installing.
  pause
  exit /b 2
)
if not exist "%~dp0Loop Meridian.exe" (
  echo Extract the entire archive before installing.
  pause
  exit /b 2
)
if not exist "%~dp0Bank\manifest.json" (
  echo Extract the entire archive before installing.
  pause
  exit /b 2
)
robocopy "%VT_BUNDLE%" "%VT_TARGET%" /E /R:1 /W:1 /NFL /NDL /NJH /NJS
if errorlevel 8 (
  echo Installation could not write to the VST3 folder.
  echo Close FL Studio and run this file as administrator, or copy the bundle manually.
  pause
  exit /b 1
)
if not exist "%VT_APP%" mkdir "%VT_APP%"
copy /Y "%~dp0Loop Meridian.exe" "%VT_APP%\Loop Meridian.exe" >nul
if errorlevel 1 (
  echo Loop Meridian could not install the desktop application. Close it and run this file as administrator.
  pause
  exit /b 1
)
robocopy "%~dp0Bank" "%VT_BANK%" /E /R:1 /W:1 /NFL /NDL /NJH /NJS
if errorlevel 8 (
  echo Loop Meridian could not install the sample bank.
  pause
  exit /b 1
)
call :save_bank_location
if errorlevel 1 (
  echo Loop Meridian could not save the sample bank location.
  echo Check that "%VT_CONFIG%\bank-location.txt" is writable.
  pause
  exit /b 1
)
echo Loop Meridian and its Mixer bridge are installed.
echo Open "%VT_APP%\Loop Meridian.exe" and scan for V Takt in FL Studio.
pause
exit /b 0

:save_bank_location
setlocal EnableDelayedExpansion
if not exist "!VT_CONFIG!\" (
  mkdir "!VT_CONFIG!" || exit /b 1
)
> "!VT_CONFIG!\bank-location.txt" echo(!VT_BANK!|| exit /b 1
exit /b 0
