@echo off
rem Build EccLogViewer for Windows with Qt 6 (MinGW kit) and gather the Qt
rem runtime next to it in build\deploy using windeployqt.
rem Override QTDIR / QTTOOLS if Qt is installed somewhere else.
setlocal
cd /d "%~dp0"
if not defined QTDIR set "QTDIR=C:\Qt\6.11.0\mingw_64"
if not defined QTTOOLS set "QTTOOLS=C:\Qt\Tools"
if not exist "%QTDIR%\bin\windeployqt.exe" ( echo Qt not found at %QTDIR% - set QTDIR. & exit /b 1 )
set "MINGW="
for /d %%d in ("%QTTOOLS%\mingw*_64") do set "MINGW=%%d"
set "PATH=%QTDIR%\bin;%MINGW%\bin;%QTTOOLS%\CMake_64\bin;%QTTOOLS%\Ninja;%PATH%"

cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QTDIR%" || exit /b 1
cmake --build "%~dp0build" || exit /b 1

if exist "%~dp0build\deploy" rmdir /s /q "%~dp0build\deploy"
mkdir "%~dp0build\deploy"
copy /y "%~dp0build\EccLogViewer.exe" "%~dp0build\deploy\" >nul || exit /b 1
windeployqt --release --no-translations --no-system-d3d-compiler --no-opengl-sw --no-quick-import ^
  --skip-plugin-types iconengines,imageformats,networkinformation,tls,generic,qmltooling ^
  "%~dp0build\deploy\EccLogViewer.exe" >nul || exit /b 1
rem The Direct3D shader compiler is only needed by Qt Quick, not by this Widgets app.
del /q "%~dp0build\deploy\dxcompiler.dll" 2>nul
echo Built %~dp0build\deploy\EccLogViewer.exe
