@echo off
setlocal enabledelayedexpansion

rem Build eLabsim_IN1_Vpp.dll, a 32-bit x86 DLL, with LLVM clang++ and lld-link.
rem
rem The paths below can be overridden with environment variables:
rem   LLVM_BIN  folder containing clang++.exe and lld-link.exe
rem   WININC    folder containing the Windows headers, e.g. windows.h
rem   WINLIB    Windows SDK x86 library folder containing kernel32.lib
rem
rem If WINLIB is not set, the newest Windows SDK found under
rem %ProgramFiles(x86)%\Windows Kits\10\Lib is used.

set "DIR=%~dp0"
if not defined LLVM_BIN set "LLVM_BIN=%ProgramFiles%\LLVM\bin"
if not defined WININC set "WININC=C:\msys64\ucrt64\include"

set "SDK_LIB_ROOT=%ProgramFiles(x86)%\Windows Kits\10\Lib"
if not defined WINLIB (
    for /f "delims=" %%d in ('dir /b /ad /o-n "%SDK_LIB_ROOT%\10.*" 2^>nul') do (
        if not defined WINLIB if exist "%SDK_LIB_ROOT%\%%d\um\x86\kernel32.lib" set "WINLIB=%SDK_LIB_ROOT%\%%d\um\x86"
    )
)

if not exist "%LLVM_BIN%\clang++.exe" (
    echo clang++.exe not found in "%LLVM_BIN%". Set LLVM_BIN to the LLVM bin folder.
    exit /b 1
)
if not exist "%WININC%\windows.h" (
    echo windows.h not found in "%WININC%". Set WININC to the folder containing windows.h.
    exit /b 1
)
if not exist "%WINLIB%\kernel32.lib" (
    echo kernel32.lib not found. Set WINLIB to the Windows SDK x86 library folder.
    exit /b 1
)

"%LLVM_BIN%\clang++.exe" --target=i686-pc-windows-gnu -O2 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector -mno-stack-arg-probe -isystem "%WININC%" -c "%DIR%eLabsim_IN1_Vpp.cpp" -o "%DIR%eLabsim_IN1_Vpp.obj"
if errorlevel 1 exit /b 1

"%LLVM_BIN%\lld-link.exe" /DLL /MACHINE:X86 /NODEFAULTLIB /ENTRY:DllMain@12 /DEF:"%DIR%eLabsim_IN1_Vpp.def" /OUT:"%DIR%eLabsim_IN1_Vpp.dll" "%DIR%eLabsim_IN1_Vpp.obj" "%WINLIB%\kernel32.lib" "%WINLIB%\user32.lib" "%WINLIB%\gdi32.lib"
if errorlevel 1 exit /b 1

echo Build succeeded: %DIR%eLabsim_IN1_Vpp.dll
