@echo off
rem Build EccLogViewer.exe with MinGW-w64 (g++ and windres must be on PATH).
setlocal
cd /d "%~dp0"
windres EccLogViewer.rc -O coff -o EccLogViewer.res.o || exit /b 1
g++ -O2 -std=c++17 -municode -mwindows -static EccLogViewer.cpp EccLogViewer.res.o -o EccLogViewer.exe -lwevtapi -lcomctl32 -lcomdlg32 -luxtheme -lgdi32 -lshell32 || exit /b 1
del /q EccLogViewer.res.o 2>nul
echo Built %~dp0EccLogViewer.exe
