@echo off
rem Build the standalone ShogiVar XBoard/CECP engine with MSVC.
rem Run from a "x64 Native Tools Command Prompt", or this script will locate vcvars.
rem Usage: build.bat  (produces svengine.exe in this directory)

setlocal
if "%VSCMD_ARG_TGT_ARCH%"=="" (
  for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
  if defined VSDIR call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
)

cl /nologo /O2 /W2 /I. /I.. /Fe:svengine.exe backend.c nullfront.c svengine.c
if errorlevel 1 (echo BUILD FAILED & exit /b 1)
del /q *.obj 2>nul
echo Built svengine.exe
echo Point it at the data files with:  set SHOGIVAR_DATA=%~dp0..\Data
endlocal
