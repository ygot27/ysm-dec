@echo off
setlocal EnableExtensions
cd /d "%~dp0"

set "OUTPUT=ysm-dec-c.exe"
set "POSTOUTPUT=ysm-post-c.exe"
set "GUIOUTPUT=ysm-dec-gui.exe"
set "ZIG_EXE="
set "GCC_EXE="
set "WINDRES_EXE="
set /a POSITIONAL_COUNT=0

:parse_args
if "%~1"=="" goto :after_parse
if /i "%~1"=="--zig" (
  if "%~2"=="" (
    echo missing path after --zig
    exit /b 1
  )
  set "ZIG_EXE=%~2"
  set "TOOLCHAIN=zig"
  shift
  shift
  goto :parse_args
)
if /i "%~1"=="--gcc" (
  if "%~2"=="" (
    echo missing path after --gcc
    exit /b 1
  )
  set "GCC_EXE=%~2"
  set "TOOLCHAIN=gcc"
  shift
  shift
  goto :parse_args
)
if /i "%~1"=="--windres" (
  if "%~2"=="" (
    echo missing path after --windres
    exit /b 1
  )
  set "WINDRES_EXE=%~2"
  shift
  shift
  goto :parse_args
)

set /a POSITIONAL_COUNT+=1
if %POSITIONAL_COUNT%==1 (
  set "OUTPUT=%~1"
) else if %POSITIONAL_COUNT%==2 (
  set "POSTOUTPUT=%~1"
) else if %POSITIONAL_COUNT%==3 (
  set "GUIOUTPUT=%~1"
) else (
  echo too many positional arguments
  echo usage: %~nx0 [--zig path-to-zig.exe ^| --gcc path-to-gcc.exe [--windres path-to-windres.exe]] [decoder.exe] [post.exe] [gui.exe]
  exit /b 1
)
shift
goto :parse_args

:after_parse

set "ROOT=%CD%"
set "ZSTDLIB=%ROOT%\tools\zstd_src\lib"
set "OUTDIR=%ROOT%\out"
set "GUIRES_ZIG=out\ysm_gui.res"
set "GUIRES_GCC=out\ysm_gui_res.o"
set "GCC_INCLUDE_FLAG="
set "GCC_LIB_FLAG="
set "GCC_INCLUDE_DIR="
set "GCC_LIB_DIR="
set "TOOL_PATH_PREFIX="
set "ZIG_CMD=zig"
set "GCC_CMD=gcc"
set "WINDRES_CMD=windres"
if not exist "%OUTDIR%" mkdir "%OUTDIR%"
call :delete_pdb_for "%OUTPUT%"
call :delete_pdb_for "%POSTOUTPUT%"
call :delete_pdb_for "%GUIOUTPUT%"

if not defined TOOLCHAIN set "TOOLCHAIN=%YSM_CC%"
if defined ZIG_EXE set "ZIG_CMD=%ZIG_EXE%"
if defined GCC_EXE set "GCC_CMD=%GCC_EXE%"
if defined WINDRES_EXE set "WINDRES_CMD=%WINDRES_EXE%"

if defined ZIG_EXE (
  for %%I in ("%ZIG_EXE%") do (
    set "TOOL_PATH_PREFIX=%%~dpI"
  )
)

if defined GCC_EXE if not defined WINDRES_EXE (
  for %%I in ("%GCC_EXE%") do (
    if exist "%%~dpIwindres.exe" set "WINDRES_CMD=%%~dpIwindres.exe"
    if exist "%%~dpI..\include\wincodec.h" set "GCC_INCLUDE_DIR=%%~dpI..\include"
    if exist "%%~dpI..\lib" set "GCC_LIB_DIR=%%~dpI..\lib"
    set "TOOL_PATH_PREFIX=%%~dpI"
    if exist "%%~dpI..\..\usr\bin" set "TOOL_PATH_PREFIX=%%~dpI;%%~dpI..\..\usr\bin"
  )
)
if defined GCC_EXE if defined WINDRES_EXE (
  for %%I in ("%GCC_EXE%") do (
    set "TOOL_PATH_PREFIX=%%~dpI"
    if exist "%%~dpI..\..\usr\bin" set "TOOL_PATH_PREFIX=%%~dpI;%%~dpI..\..\usr\bin"
  )
)
if defined WINDRES_EXE if not defined GCC_EXE (
  for %%I in ("%WINDRES_EXE%") do (
    set "TOOL_PATH_PREFIX=%%~dpI"
  )
)
if defined TOOL_PATH_PREFIX set "PATH=%TOOL_PATH_PREFIX%;%PATH%"

if not defined TOOLCHAIN (
  where "%ZIG_CMD%" >nul 2>nul
  if not errorlevel 1 set "TOOLCHAIN=zig"
)
if not defined TOOLCHAIN (
  where "%GCC_CMD%" >nul 2>nul
  if not errorlevel 1 set "TOOLCHAIN=gcc"
)

if not defined TOOLCHAIN (
  echo no supported compiler found in PATH
  echo supported compilers: zig, gcc
  exit /b 1
)

if /i "%TOOLCHAIN%"=="zig" goto :build_with_zig
if /i "%TOOLCHAIN%"=="gcc" goto :build_with_gcc

echo unsupported YSM_CC value: %TOOLCHAIN%
echo expected one of: zig, gcc
exit /b 1

:build_with_zig
if "%ZIG_CMD%"=="zig" (
  where zig >nul 2>nul
  if errorlevel 1 (
    echo zig not found in PATH
    exit /b 1
  )
) else (
  if not exist "%ZIG_CMD%" (
    echo zig executable not found: %ZIG_CMD%
    exit /b 1
  )
)

"%ZIG_CMD%" rc /fo "%GUIRES_ZIG%" csrc\ysm_gui.rc
if errorlevel 1 (
  echo zig rc GUI resource failed
  exit /b 1
)

"%ZIG_CMD%" cc ^
  -target x86_64-windows-gnu ^
  -std=c11 ^
  -O2 ^
  -s ^
  -Wall ^
  -Wextra ^
  -municode ^
  -I "%ZSTDLIB%" ^
  csrc\ysm_dec.c ^
  csrc\zstddeclib.c ^
  -o "%OUTPUT%"
if errorlevel 1 (
  echo zig cc failed
  exit /b 1
)

"%ZIG_CMD%" cc ^
  -target x86_64-windows-gnu ^
  -std=c11 ^
  -O2 ^
  -s ^
  -Wall ^
  -Wextra ^
  -municode ^
  csrc\ysm_post.c ^
  -lz ^
  -lwindowscodecs ^
  -lole32 ^
  -luuid ^
  -o "%POSTOUTPUT%"
if errorlevel 1 (
  echo zig cc post failed
  exit /b 1
)

"%ZIG_CMD%" cc ^
  -target x86_64-windows-gnu ^
  -std=c11 ^
  -O2 ^
  -s ^
  -Wall ^
  -Wextra ^
  -municode ^
  "-Wl,--subsystem,windows" ^
  csrc\ysm_gui.c ^
  "%GUIRES_ZIG%" ^
  -lgdi32 ^
  -lcomctl32 ^
  -lcomdlg32 ^
  -lshell32 ^
  -lole32 ^
  -luuid ^
  -o "%GUIOUTPUT%"
if errorlevel 1 (
  echo zig cc GUI failed
  exit /b 1
)

goto :build_done

:build_with_gcc
if "%GCC_CMD%"=="gcc" (
  where gcc >nul 2>nul
  if errorlevel 1 (
    echo gcc not found in PATH
    exit /b 1
  )
) else (
  if not exist "%GCC_CMD%" (
    echo gcc executable not found: %GCC_CMD%
    exit /b 1
  )
)

if "%WINDRES_CMD%"=="windres" (
  where windres >nul 2>nul
  if errorlevel 1 (
    echo windres not found in PATH
    echo GCC GUI build requires windres for csrc\ysm_gui.rc
    exit /b 1
  )
) else (
  if not exist "%WINDRES_CMD%" (
    echo windres executable not found: %WINDRES_CMD%
    exit /b 1
  )
)

if defined YSM_GCC_INCLUDE (
  set "GCC_INCLUDE_DIR=%YSM_GCC_INCLUDE%"
) else (
  if not defined GCC_INCLUDE_DIR if exist "D:\mingw-w64-v11.0.0\mingw-w64-headers\include\wincodec.h" (
    set "GCC_INCLUDE_DIR=D:\mingw-w64-v11.0.0\mingw-w64-headers\include"
  )
)

if defined YSM_GCC_LIB (
  set "GCC_LIB_DIR=%YSM_GCC_LIB%"
)

if defined GCC_INCLUDE_DIR (
  set "GCC_INCLUDE_FLAG=-I\"%GCC_INCLUDE_DIR%\""
)
if defined GCC_LIB_DIR (
  set "GCC_LIB_FLAG=-L\"%GCC_LIB_DIR%\""
)

if defined GCC_INCLUDE_DIR (
  if not exist "%GCC_INCLUDE_DIR%\wincodec.h" (
    echo gcc include directory does not contain wincodec.h: %GCC_INCLUDE_DIR%
    echo set YSM_GCC_INCLUDE to the directory that contains wincodec.h, or build with zig
    exit /b 1
  )
) else (
  echo. | "%GCC_CMD%" -E -x c -include wincodec.h - >nul 2>nul
  if errorlevel 1 (
    echo gcc environment is missing wincodec.h
    echo set YSM_GCC_INCLUDE to the directory that contains wincodec.h, or build with zig
    exit /b 1
  )
)

if defined GCC_LIB_DIR (
  if not exist "%GCC_LIB_DIR%\libwindowscodecs.a" (
    echo gcc library directory does not contain libwindowscodecs.a: %GCC_LIB_DIR%
    echo set YSM_GCC_LIB to the directory that contains libwindowscodecs.a, or build with zig
    exit /b 1
  )
) else (
  for /f "usebackq delims=" %%I in (`cmd /c ""%GCC_CMD%" -print-file-name=libwindowscodecs.a"`) do set "WINDOWSCODECS_LIB=%%I"
  if "%WINDOWSCODECS_LIB%"=="libwindowscodecs.a" (
    echo gcc environment is missing libwindowscodecs.a
    echo set YSM_GCC_LIB to the directory that contains libwindowscodecs.a, or build with zig
    exit /b 1
  )
)

if not defined GCC_INCLUDE_DIR if "%GCC_INCLUDE_FLAG%"=="" (
  echo gcc environment is missing wincodec.h
  echo set YSM_GCC_INCLUDE to the directory that contains wincodec.h, or build with zig
  exit /b 1
)

"%WINDRES_CMD%" csrc\ysm_gui.rc -O coff -o "%GUIRES_GCC%"
if errorlevel 1 (
  echo windres GUI resource compile failed
  exit /b 1
)

"%GCC_CMD%" ^
  -std=gnu11 ^
  -O2 ^
  -Wall ^
  -Wextra ^
  -I "%ZSTDLIB%" ^
  %GCC_INCLUDE_FLAG% ^
  csrc\ysm_dec.c ^
  csrc\zstddeclib.c ^
  csrc\gcc_wmain_shim.c ^
  -o "%OUTPUT%"
if errorlevel 1 (
  echo gcc build failed
  exit /b 1
)

"%GCC_CMD%" ^
  -std=gnu11 ^
  -O2 ^
  -Wall ^
  -Wextra ^
  %GCC_INCLUDE_FLAG% ^
  %GCC_LIB_FLAG% ^
  csrc\ysm_post.c ^
  csrc\gcc_wmain_shim.c ^
  -lz ^
  -lwindowscodecs ^
  -lole32 ^
  -luuid ^
  -o "%POSTOUTPUT%"
if errorlevel 1 (
  echo gcc post build failed
  exit /b 1
)

"%GCC_CMD%" ^
  -std=gnu11 ^
  -O2 ^
  -Wall ^
  -Wextra ^
  -mwindows ^
  %GCC_INCLUDE_FLAG% ^
  %GCC_LIB_FLAG% ^
  csrc\ysm_gui.c ^
  csrc\gcc_wwinmain_shim.c ^
  "%GUIRES_GCC%" ^
  -lgdi32 ^
  -lcomctl32 ^
  -lcomdlg32 ^
  -lshell32 ^
  -lole32 ^
  -luuid ^
  -o "%GUIOUTPUT%"
if errorlevel 1 (
  echo gcc GUI build failed
  exit /b 1
)

:build_done
call :delete_pdb_for "%OUTPUT%"
call :delete_pdb_for "%POSTOUTPUT%"
call :delete_pdb_for "%GUIOUTPUT%"
echo using toolchain %TOOLCHAIN%
echo built %OUTPUT%
echo built %POSTOUTPUT%
echo built %GUIOUTPUT%
exit /b 0

:delete_pdb_for
for %%I in ("%~1") do (
  if exist "%%~dpnI.pdb" del /q "%%~dpnI.pdb" >nul 2>nul
)
exit /b 0
