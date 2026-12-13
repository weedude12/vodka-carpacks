@echo off
rem Builds VODKA-CarPacks.dll with MSVC (Visual Studio 2022, "Desktop development with C++").
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /O2 /MT /W4 /LD src\carpacks.c /Fe:VODKA-CarPacks.dll /link psapi.lib
