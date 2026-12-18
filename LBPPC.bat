@echo off
rem Opens the LBPPC launcher (launcher\lbppc_launcher.py) without a console window. Development builds use
rem MSYS2's CLANG64 Python, the one the build uses (MSYS2_ROOT, else C:\msys64, else D:\msys64); any Python 3 with Tk
rem and Pillow works. Double-click this file to open the launcher.
cd /d "%~dp0"
set "LBPPC_PYW="
if defined MSYS2_ROOT if exist "%MSYS2_ROOT%\clang64\bin\pythonw.exe" set "LBPPC_PYW=%MSYS2_ROOT%\clang64\bin\pythonw.exe"
if not defined LBPPC_PYW if exist "C:\msys64\clang64\bin\pythonw.exe" set "LBPPC_PYW=C:\msys64\clang64\bin\pythonw.exe"
if not defined LBPPC_PYW if exist "D:\msys64\clang64\bin\pythonw.exe" set "LBPPC_PYW=D:\msys64\clang64\bin\pythonw.exe"
if not defined LBPPC_PYW (
    where pythonw >nul 2>nul && set "LBPPC_PYW=pythonw"
)
if not defined LBPPC_PYW (
    rem No Python found: say so instead of closing silently.
    mshta "javascript:alert('LBPPC: no Python found.\n\nInstall MSYS2 with its CLANG64 Python (C:\\msys64 or D:\\msys64), or set MSYS2_ROOT to your MSYS2 folder.');close()"
    exit /b 1
)
start "" "%LBPPC_PYW%" "%~dp0launcher\lbppc_launcher.py"
