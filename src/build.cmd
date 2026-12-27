@echo off
setlocal enabledelayedexpansion

rem Build Rc7 64 bits - native x64 C++ /MT Win32 app.
rem Uses vswhere to locate VS 2022 Community and vcvars64.bat.

set "ROOT=%~dp0"
for %%I in ("%ROOT%..") do set "OUTROOT=%%~fI"
set "SRC=%ROOT%"
set "OUT=%OUTROOT%\build"
if not exist "%OUT%" mkdir "%OUT%"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VCVARS="
if exist "%VSWHERE%" (
  for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
    if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
  )
)
if "%VCVARS%"=="" (
  if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" (
    set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
  )
)
if "%VCVARS%"=="" (
  echo [build] ERROR: vcvars64.bat not found
  exit /b 1
)

call "%VCVARS%" >nul
if errorlevel 1 (
  echo [build] ERROR: vcvars64 failed
  exit /b 1
)

pushd "%SRC%"
rc /nologo /fo "%OUT%\resource.res" resource.rc
if errorlevel 1 (
  echo [build] ERROR: rc failed
  popd
  exit /b 1
)

cl /nologo /O2 /EHsc /MT /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DUNICODE_DISABLED /D_UNICODE_DISABLED ^
   /Fo"%OUT%\\" /Fe"%OUT%\Rc7_64.exe" main.cpp editor.cpp "%OUT%\resource.res" ^
   /link /SUBSYSTEM:WINDOWS /MACHINE:X64 /ENTRY:WinMainCRTStartup kernel32.lib user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib winmm.lib advapi32.lib
if errorlevel 1 (
  echo [build] ERROR: link failed
  popd
  exit /b 1
)
popd

echo [build] OK: %OUT%\Rc7_64.exe
exit /b 0
