@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"

set "EXAMPLES_DIR=%CD%\examples"
set "OUT_DIR=%CD%\analysis_tmp\examples_c_full"
if not "%~1"=="" set "EXAMPLES_DIR=%~1"
if not "%~2"=="" set "OUT_DIR=%~2"

if not exist "%EXAMPLES_DIR%" (
  echo [failed] missing examples directory: %EXAMPLES_DIR%
  echo usage: %~nx0 ^<examples-dir^> [out-dir]
  exit /b 1
)

call ".\build_ysm_dec.bat"
if errorlevel 1 exit /b 1

if exist "%OUT_DIR%" rmdir /s /q "%OUT_DIR%"
mkdir "%OUT_DIR%" || exit /b 1

set /a total=0
set /a passed=0
set /a failed=0

for %%F in ("%EXAMPLES_DIR%\*.ysm") do (
  set /a total+=1
  set "sample_out=%OUT_DIR%\!total!_%%~nF"
  call :run_one "%%~fF" "!sample_out!"
)

echo total=!total! passed=!passed! failed=!failed!
if not "!failed!"=="0" exit /b 1
exit /b 0

:run_one
set "INPUT=%~1"
set "SAMPLE_OUT=%~2"
echo === %INPUT% ===
call ".\launch_ysm_c_unpack.bat" "%INPUT%" "%SAMPLE_OUT%"
if errorlevel 1 (
  set /a failed+=1
  echo [failed] command returned %errorlevel%
  echo.
  exit /b 0
)
if not exist "%SAMPLE_OUT%\restored\restore_manifest.json" (
  set /a failed+=1
  echo [failed] missing restore_manifest.json
  echo.
  exit /b 0
)
if not exist "%SAMPLE_OUT%\pack_recovered\pack_manifest.json" (
  set /a failed+=1
  echo [failed] missing pack_manifest.json
  echo.
  exit /b 0
)
if not exist "%SAMPLE_OUT%\restored\animations\manifest.json" (
  set /a failed+=1
  echo [failed] missing restored animations manifest.json
  echo.
  exit /b 0
)
if not exist "%SAMPLE_OUT%\pack_recovered\main_mesh.bbmodel" (
  set /a failed+=1
  echo [failed] missing main_mesh.bbmodel
  echo.
  exit /b 0
)
if /i "%~n1"=="sample" (
  if not exist "%SAMPLE_OUT%\pack_recovered\controller\main.animation_controllers.json" (
    set /a failed+=1
    echo [failed] sample missing controller json
    echo.
    exit /b 0
  )
  if not exist "%SAMPLE_OUT%\pack_recovered\textures\gui\foreground.png" (
    set /a failed+=1
    echo [failed] sample missing gui foreground
    echo.
    exit /b 0
  )
  if not exist "%SAMPLE_OUT%\pack_recovered\textures\gui\background.png" (
    set /a failed+=1
    echo [failed] sample missing gui background
    echo.
    exit /b 0
  )
)
set /a passed+=1
echo [ok]
echo.
exit /b 0
