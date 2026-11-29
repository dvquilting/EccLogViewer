@echo off
rem Build EccLogViewer.exe with Visual Studio (MSVC).
setlocal
cd /d "%~dp0"
where cl >nul 2>nul
if errorlevel 1 (
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  for /f "usebackq tokens=*" %%i in (`call "%%VSWHERE%%" -latest -products * -property installationPath`) do set "VSDIR=%%i"
  if not defined VSDIR ( echo Visual Studio not found. & exit /b 1 )
  set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
  call "%%VSDIR%%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
)
rc /nologo EccLogViewer.rc || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /W4 /DNDEBUG EccLogViewer.cpp EccLogViewer.res /Fe:EccLogViewer.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:NO || exit /b 1
del /q EccLogViewer.obj EccLogViewer.res 2>nul
echo Built %~dp0EccLogViewer.exe
