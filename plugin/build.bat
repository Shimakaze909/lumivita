@echo off
rem Build lumivita.skprx - run on Windows
cd /d %~dp0
set GCC=C:\vitasdk\bin\arm-vita-eabi-gcc.exe
set LIB=C:\vitasdk\arm-vita-eabi\lib
set GCCLIB=C:\vitasdk\lib\gcc\arm-vita-eabi\15.2.0\libgcc.a

echo == compile ==
%GCC% -nostdlib -D__VITA_KERNEL__ -O2 -std=gnu99 -Wall -Wextra -Iinclude -c lumivita.c -o lumivita.o
if errorlevel 1 exit /b 1

echo == link ==
%GCC% -nostdlib -Wl,-q lumivita.o ^
  %LIB%\libSceGpioForDriver_stub.a ^
  %LIB%\libSceIofilemgrForDriver_stub.a ^
  %LIB%\libSceThreadmgrForDriver_stub.a ^
  %LIB%\libSceKernelSuspendForDriver_stub.a ^
  %LIB%\libSceSysmemForDriver_stub.a ^
  lib\libtaihenForKernel_stub.a ^
  %GCCLIB% -o lumivita.elf
if errorlevel 1 exit /b 1

echo == package ==
C:\vitasdk\bin\vita-elf-create.exe -e lumivita.yml lumivita.elf lumivita.velf taihen.json
if errorlevel 1 exit /b 1
C:\vitasdk\bin\vita-make-fself.exe -c lumivita.velf lumivita.skprx
if errorlevel 1 exit /b 1

echo == done: lumivita.skprx ==
dir lumivita.skprx
