@echo off
setlocal

rem Locate a Visual Studio installation with the C++ toolset instead of assuming an install path.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [build] vswhere.exe not found. Install Visual Studio 2022 with the "Desktop development with C++" workload.
    exit /b 1
)

set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH (
    echo [build] no Visual Studio installation with the MSVC x64 toolset was found.
    exit /b 1
)

echo [build] using %VSPATH%

rem vcvars64.bat itself shells out to vswhere; put it on PATH so that step stays quiet.
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [build] vcvars64.bat failed.
    exit /b 1
)

pushd "%~dp0"
if not exist out mkdir out

cl /nologo /std:c++20 /EHsc /W4 /O2 /utf-8 ^
   /Fe:out\rendezvous_harness.exe /Fo:out\ ^
   /I"..\..\src\client\component" ^
   main.cpp ..\..\src\client\component\rendezvous.cpp ..\..\src\client\component\host_endpoints.cpp ^
   ws2_32.lib iphlpapi.lib
set status=%errorlevel%
popd
exit /b %status%
