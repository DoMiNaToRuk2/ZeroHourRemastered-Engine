@echo off
rem 0 Hour Remastered: builds the FFmpeg video harness (a local test tool, never shipped).
rem It compiles the branch's FFmpegFile.cpp, FFmpegVideoPlayer.cpp and FFmpegMovieAudio.cpp unchanged against the small
rem engine stand-ins in stubs\, links the LGPL FFmpeg DLLs delay-loaded exactly as the game does, and copies the DLLs
rem next to harness.exe.
rem Usage: build.bat <vcpkg installed triplet dir, e.g. %LOCALAPPDATA%\zhr\video\installed\x86-windows-static-md-ffmpeg> <output dir>
rem Run it from an x86 developer prompt or let it call vcvarsall (MSVC 14.52, as tools\build-go.bat).
setlocal
set "FF=%~f1"
set "OUT=%~f2"
if "%OUT%"=="" (echo Usage: build.bat ^<ffmpeg triplet dir^> ^<output dir^> & exit /b 1)
set "H=%~dp0"
set "SRC=%H%..\..\Core\GameEngineDevice"
if not defined VCToolsVersion (
  set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
  call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64_x86 -vcvars_ver=14.52 >nul || exit /b 1
)
if not exist "%OUT%" mkdir "%OUT%"
cd /d "%OUT%" || exit /b 1
set "DL="
for %%L in (avcodec avformat avutil swresample swscale) do (
  for %%F in ("%FF%\bin\%%L-*.dll") do (
    copy /y "%%~fF" "%OUT%\" >nul
    call set "DL=%%DL%% /DELAYLOAD:%%~nxF"
  )
)
cl /nologo /std:c++20 /EHsc /O2 /MD /W3 /DWIN32 /D_WINDOWS /D_CRT_SECURE_NO_WARNINGS /DRTS_FFMPEG_DELAYLOAD /I"%H%stubs" /I"%SRC%\Include" /external:I"%FF%\include" /external:W0 ^
  "%H%main.cpp" "%SRC%\Source\VideoDevice\FFmpeg\FFmpegFile.cpp" "%SRC%\Source\VideoDevice\FFmpeg\FFmpegMovieAudio.cpp" "%SRC%\Source\VideoDevice\FFmpeg\FFmpegVideoPlayer.cpp" ^
  /Fe:"%OUT%\harness.exe" /link /LIBPATH:"%FF%\lib" avformat.lib avcodec.lib swscale.lib swresample.lib avutil.lib ole32.lib user32.lib winmm.lib delayimp.lib %DL% || exit /b 1
echo HARNESS BUILD OK
