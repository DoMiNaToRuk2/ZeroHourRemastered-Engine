@echo off
rem 0 Hour Remastered: builds the 32-bit game WITH the FFmpeg video player (preset win32-vcpkg-ffmpeg), for the A/B
rem tests in docs\FFMPEG_VIDEO.md section 6. The shipped build (tools\build-go.bat, FFmpeg off) is not affected.
rem Usage: build-ffmpeg-variant.bat configure|build <work dir without spaces, e.g. %LOCALAPPDATA%\zhr\video> [jobs]
rem   configure  runs vcpkg (hold %TEMP%\zhr_vcpkg.lock while it runs) and CMake
rem   build      compiles z_generals into build\win32-vcpkg-ffmpeg\GeneralsMD\Release (FFmpeg DLLs copied next to it)
rem vcpkg writes only to <work dir>\installed (this variant's own VCPKG_INSTALLED_DIR; FFmpeg's build cannot handle the
rem space in "AI PROJECTS"), %LOCALAPPDATA%\vcpkg\bt32ff and vcpkg's download/binary caches. Never touches GameData,
rem go-src's build, go-src's vcpkg_installed or the Steam install. Start it at BelowNormal priority.
setlocal
set "MODE=%~1"
set "WORK=%~f2"
set "JOBS=%~3"
if "%WORK%"=="" (echo Usage: build-ffmpeg-variant.bat configure^|build ^<work dir^> [jobs] & exit /b 1)
if "%JOBS%"=="" set "JOBS=12"
set "SRCDIR=%~dp0.."
set "ZHR=%LOCALAPPDATA%\zhr"
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64_x86 -vcvars_ver=14.52 >nul || exit /b 1
set "VCPKG_ROOT=%ZHR%\vcpkg"
set "VCPKG_DISABLE_METRICS=1"
set "VCPKG_MAX_CONCURRENCY=%JOBS%"
set "CMAKE_BUILD_PARALLEL_LEVEL=%JOBS%"
cd /d "%SRCDIR%" || exit /b 1
if /i "%MODE%"=="configure" (
  if not exist "%WORK%\triplets" mkdir "%WORK%\triplets"
  rem The same base triplet as tools\build-go.bat uses (project root tools\triplets: deps built with MSVC 14.51),
  rem plus this branch's FFmpeg triplet, which includes it and only makes ffmpeg a DLL.
  if exist "%SRCDIR%\..\tools\triplets\x86-windows-static-md.cmake" (
    copy /y "%SRCDIR%\..\tools\triplets\x86-windows-static-md.cmake" "%WORK%\triplets\" >nul
  ) else (
    copy /y "%SRCDIR%\triplets\x86-windows-static-md.cmake" "%WORK%\triplets\" >nul
  )
  copy /y "%SRCDIR%\triplets\x86-windows-static-md-ffmpeg.cmake" "%WORK%\triplets\" >nul
  cmake --preset win32-vcpkg-ffmpeg "-DVCPKG_OVERLAY_TRIPLETS=%WORK%\triplets" "-DVCPKG_INSTALLED_DIR=%WORK%\installed" || exit /b 1
  echo CONFIGURE OK
  exit /b 0
)
if /i "%MODE%"=="build" (
  cmake --build build\win32-vcpkg-ffmpeg --config Release --target z_generals -j %JOBS% || exit /b 1
  echo BUILD OK
  exit /b 0
)
echo Unknown mode "%MODE%"
exit /b 1
