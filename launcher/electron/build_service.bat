@echo off
setlocal
rem Builds one service per game for the single Electron launcher.
cd /d "%~dp0\..\.."
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo Visual Studio with the C++ workload was not found: run build.bat once, it sets it up.
    exit /b 1
)
call "%VSDIR%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 >nul
set "VSCMAKE=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake"
set "PATH=%VSCMAKE%\CMake\bin;%VSCMAKE%\Ninja;%VSDIR%\VC\Tools\Llvm\x64\bin;%ProgramFiles%\LLVM\bin;%PATH%"
echo SERVICE_PROGRESS: Building NightFire service...
cmake -S sdk\launcher -B out\nightfire\service -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DLAUNCHER_GAME="%CD%\games\nightfire\metadata" || exit /b 1
cmake --build out\nightfire\service --target launcher_service || exit /b 1
echo BUILD OK: out\nightfire\service\NightFireLauncherService.exe
echo SERVICE_PROGRESS: NightFire service complete.
rem Each service embeds its game's metadata and uses the same launcher core.
echo SERVICE_PROGRESS: Building Agent Under Fire service...
cmake -S sdk\launcher -B out\auf\service -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DLAUNCHER_GAME="%CD%\games\auf\metadata" || exit /b 1
cmake --build out\auf\service --target launcher_service || exit /b 1
echo BUILD OK: out\auf\service\AgentUnderFireLauncherService.exe
echo SERVICE_PROGRESS: Agent Under Fire service complete.
echo SERVICE_PROGRESS: Building Everything or Nothing service...
cmake -S sdk\launcher -B out\eon\service -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DLAUNCHER_GAME="%CD%\games\eon\metadata" || exit /b 1
cmake --build out\eon\service --target launcher_service || exit /b 1
echo BUILD OK: out\eon\service\EoNLauncherService.exe
echo SERVICE_PROGRESS: Everything or Nothing service complete.
echo SERVICE_PROGRESS: Building From Russia with Love service...
cmake -S sdk\launcher -B out\frwl\service -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DLAUNCHER_GAME="%CD%\games\frwl\metadata" || exit /b 1
cmake --build out\frwl\service --target launcher_service || exit /b 1
echo BUILD OK: out\frwl\service\FRWLLauncherService.exe
echo SERVICE_PROGRESS: From Russia with Love service complete.
echo SERVICE_PROGRESS: Building GoldenEye: Rogue Agent service...
cmake -S sdk\launcher -B out\rogueagent\service -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DLAUNCHER_GAME="%CD%\games\rogueagent\metadata" || exit /b 1
cmake --build out\rogueagent\service --target launcher_service || exit /b 1
echo BUILD OK: out\rogueagent\service\RogueAgentLauncherService.exe
echo SERVICE_PROGRESS: GoldenEye: Rogue Agent service complete.
