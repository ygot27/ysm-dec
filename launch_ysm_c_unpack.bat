@echo off
setlocal EnableExtensions
cd /d "%~dp0"

if "%~1"=="" (
  echo usage: %~nx0 input.ysm [out-dir]
  exit /b 1
)

set "INPUT=%~1"
set "OUTDIR=%~2"
if not defined OUTDIR set "OUTDIR=%CD%\unpacked_c\%~n1"

if not exist ".\ysm-dec-c.exe" (
  echo [failed] missing .\ysm-dec-c.exe
  echo please run build_ysm_dec.bat first
  exit /b 1
)

if not exist ".\ysm-post-c.exe" (
  echo [failed] missing .\ysm-post-c.exe
  echo please run build_ysm_dec.bat first
  exit /b 1
)

".\ysm-dec-c.exe" "%INPUT%" "%OUTDIR%"
if errorlevel 1 exit /b %errorlevel%

".\ysm-post-c.exe" "%OUTDIR%"
exit /b %errorlevel%
