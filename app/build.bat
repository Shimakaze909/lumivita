@echo off
rem Build LumiVita.vpk - run on Windows
cd /d %~dp0
set VITASDK=C:\vitasdk
"C:\Program Files\CMake\bin\cmake.exe" -G Ninja -B build -S . -DCMAKE_TOOLCHAIN_FILE=C:/vitasdk/share/vita.toolchain.cmake
if errorlevel 1 exit /b 1
"C:\Program Files\CMake\bin\cmake.exe" --build build
if errorlevel 1 exit /b 1
echo == done: build\lumivita_vpk\ ==
dir build\lumivita_vpk
