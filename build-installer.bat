@echo off
rem Build EccLogViewer.exe (MSVC) and then the Inno Setup installer.
setlocal
cd /d "%~dp0"
call "%~dp0build.bat" || exit /b 1
cd /d "%~dp0"
set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" ( echo Inno Setup 6 not found - install it from https://jrsoftware.org/isdl.php & exit /b 1 )
"%ISCC%" /Q "%~dp0installer\EccLogViewer.iss" || exit /b 1
echo Installer: %~dp0installer\Output
