@echo off
rem Build the Debug configuration and run every test: scripts\test-windows.cmd
rem Takes a few minutes. Same VSDEVCMD override as build-windows.cmd.
setlocal
call "%~dp0build-windows.cmd" debug || exit /b 1
if "%VSDEVCMD%"=="" set VSDEVCMD=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat
call "%VSDEVCMD%" -arch=arm64 -host_arch=arm64 >nul 2>&1
cd /d "%~dp0..\build\windows-msvc-debug"
ctest --output-on-failure
exit /b %errorlevel%
