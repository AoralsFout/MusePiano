@echo off
setlocal
chcp 65001 >nul
pushd "%~dp0.."
if defined VSCMD_VER goto configure
set "piano_vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%piano_vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "piano_vs=%%i"
if not defined piano_vs exit /b 1
call "%piano_vs%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 1
:configure
if exist "%VSINSTALLDIR%Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" set "PATH=%VSINSTALLDIR%Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSINSTALLDIR%Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
set "VSLANG=1033"
cmake %* -S . -B build-x64 -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release -DCMAKE_TRY_COMPILE_CONFIGURATION=Release
if errorlevel 1 exit /b 1
cmake --build build-x64
if errorlevel 1 exit /b 1
ctest --test-dir build-x64 --output-on-failure
if errorlevel 1 exit /b 1
cpack --config build-x64/CPackConfig.cmake -B dist
exit /b %errorlevel%
