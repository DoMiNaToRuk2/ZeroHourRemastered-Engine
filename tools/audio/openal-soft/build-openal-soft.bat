@echo off
rem 0 Hour Remastered (OpenAL back end): builds OpenAL Soft as a DLL with the project's vcpkg, for RTS_OPENAL_SOFT_DIR.
rem Usage: build-openal-soft.bat <install root> [x86^|x64]
rem   then configure the game with -DRTS_BUILD_OPTION_OPENAL=ON -DRTS_OPENAL_SOFT_DIR=<install root>\<arch>-windows-static-md
rem Uses its own manifest and triplets (this folder), so the game's own vcpkg packages and their ABI hashes are untouched.
rem The install root must not contain spaces if other ports ever join this manifest (OpenAL Soft itself is fine).
setlocal
set "HERE=%~dp0"
set "OUT=%~f1"
set "ARCH=%~2"
if "%OUT%"=="" (echo Usage: build-openal-soft.bat ^<install root^> [x86^|x64] & exit /b 1)
if "%ARCH%"=="" set "ARCH=x86"
set "ZHR=%LOCALAPPDATA%\zhr"
set "VCPKG_ROOT=%ZHR%\vcpkg"
set "VCPKG_DISABLE_METRICS=1"
"%VCPKG_ROOT%\vcpkg.exe" install --x-manifest-root="%HERE%." --overlay-triplets="%HERE%triplets" --triplet=%ARCH%-windows-static-md --host-triplet=x64-windows --x-install-root="%OUT%" "--x-buildtrees-root=%LOCALAPPDATA%\vcpkg\bt" || exit /b 1
if not exist "%OUT%\%ARCH%-windows-static-md\bin\OpenAL32.dll" (echo OpenAL32.dll was not built as a DLL & exit /b 1)
echo OPENAL SOFT OK: %OUT%\%ARCH%-windows-static-md
