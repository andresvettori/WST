@echo off
rem Build WST for Windows ARM64 with the CMake presets.
rem   scripts\build-windows.cmd [debug|release] [ninja targets...]
rem Default: debug, all targets. Release default targets: worker stexec wst_frame_dump wst_mkdisk wst_fatimg wst_midi_probe wst-tray.
rem Set VSDEVCMD to the full path of VsDevCmd.bat if Visual Studio is not in the default BuildTools folder.
setlocal
set ROOT=%~dp0..
set CFG=%~1
if "%CFG%"=="" set CFG=debug
shift
if "%VSDEVCMD%"=="" set VSDEVCMD=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat
call "%VSDEVCMD%" -arch=arm64 -host_arch=arm64 >nul 2>&1
if errorlevel 1 ( echo Cannot load the Visual Studio ARM64 environment from "%VSDEVCMD%" & exit /b 1 )
cd /d "%ROOT%"
if not exist build\windows-msvc-%CFG%\build.ninja (
  cmake --preset windows-msvc-%CFG% || exit /b 1
)
set TARGETS=
:next
if "%~1"=="" goto go
set TARGETS=%TARGETS% %~1
shift
goto next
:go
if "%TARGETS%"=="" if "%CFG%"=="release" set TARGETS=worker stexec wst_frame_dump wst_mkdisk wst_fatimg wst_midi_probe wst-tray
if "%TARGETS%"=="" ( cmake --build build\windows-msvc-%CFG% --parallel ) else ( cmake --build build\windows-msvc-%CFG% --parallel --target %TARGETS% )
exit /b %errorlevel%
