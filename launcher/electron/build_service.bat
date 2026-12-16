@echo off
setlocal
rem Builds the one launcher service every game shares (it reads each game's metadata at run time).
rem Skipped when out\launcher\service\LauncherService.exe is newer than everything it is built from.
cd /d "%~dp0\..\.."
set "OUT=out\launcher\service"
if exist "%OUT%\LauncherService.exe" (
    powershell -NoProfile -Command "$exe=(Get-Item '%OUT%\LauncherService.exe').LastWriteTimeUtc; $new=Get-ChildItem sdk\launcher,sdk\runtime\kernel\disc.cpp,sdk\runtime\core\log.cpp -Recurse -File | Where-Object { $_.LastWriteTimeUtc -gt $exe } | Select-Object -First 1; if ($new) { exit 1 } else { exit 0 }"
    if not errorlevel 1 (
        echo SERVICE_PROGRESS: Launcher service is up to date.
        echo BUILD OK: %OUT%\LauncherService.exe ^(unchanged^)
        exit /b 0
    )
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo Visual Studio with the C++ workload was not found: run build-launcher.bat, it sets it up.
    exit /b 1
)
call "%VSDIR%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 >nul
set "VSCMAKE=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake"
set "PATH=%VSCMAKE%\CMake\bin;%VSCMAKE%\Ninja;%VSDIR%\VC\Tools\Llvm\x64\bin;%ProgramFiles%\LLVM\bin;%PATH%"
echo SERVICE_PROGRESS: Building the launcher service...
cmake -S sdk\launcher -B %OUT% -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ || exit /b 1
cmake --build %OUT% --target launcher_service || exit /b 1
echo BUILD OK: %OUT%\LauncherService.exe
echo SERVICE_PROGRESS: Launcher service complete.
