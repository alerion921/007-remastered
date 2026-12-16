@echo off
setlocal
rem build-launcher.bat: build 007Remastered.exe; use "build-launcher run" to start it afterward.
rem The PowerShell implementation is embedded below so this remains a single file.
cd /d "%~dp0"
set "LAUNCHER_BUILD_FILE=%~f0"
set "LAUNCHER_BUILD_MODE=%~1"
powershell.exe -NoLogo -NoProfile -Command "$lines = Get-Content -LiteralPath $env:LAUNCHER_BUILD_FILE; $marker = [Array]::IndexOf($lines, ':__POWERSHELL__'); if ($marker -lt 0) { exit 1 }; & ([scriptblock]::Create(($lines[($marker + 1)..($lines.Length - 1)] -join [Environment]::NewLine)))"
set "BUILD_EXIT=%ERRORLEVEL%"
if not "%BUILD_EXIT%"=="0" goto :finish
if /i "%~1"=="run" exit /b 0
:finish
echo.
pause
exit /b %BUILD_EXIT%
:__POWERSHELL__
$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path
$runAfter = $env:LAUNCHER_BUILD_MODE -ieq 'run'
$programFiles = if ($env:ProgramW6432) { $env:ProgramW6432 } else { $env:ProgramFiles }
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsSetup = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\setup.exe'
$vcComponent = 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64'
$clangComponents = @('Microsoft.VisualStudio.Component.VC.Llvm.Clang','Microsoft.VisualStudio.Component.VC.Llvm.ClangToolset')
$arch = if ($env:PROCESSOR_ARCHITEW6432) { $env:PROCESSOR_ARCHITEW6432 } else { $env:PROCESSOR_ARCHITECTURE }

function Refresh-ToolPath {
    $paths = @($env:Path, [Environment]::GetEnvironmentVariable('Path','Machine'),
        [Environment]::GetEnvironmentVariable('Path','User'),
        (Join-Path $programFiles 'nodejs'), (Join-Path $programFiles 'Git\cmd'),
        (Join-Path $programFiles 'LLVM\bin'), (Join-Path $env:LOCALAPPDATA 'Programs\Git\cmd'))
    $env:Path = (($paths -join ';') -split ';' | Where-Object { $_ } | Select-Object -Unique) -join ';'
    $env:Path = [Environment]::ExpandEnvironmentVariables($env:Path)
}
function Has-Tool([string]$name) {
    return [bool](Get-Command $name -CommandType Application -ErrorAction SilentlyContinue)
}
function Install-Official([string]$url, [string]$extension, [scriptblock]$install) {
    $folder = Join-Path ([IO.Path]::GetTempPath()) ('007-build-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $folder | Out-Null
    $file = Join-Path $folder ('installer' + $extension)
    try {
        Write-Host '       Downloading official installer...'
        # Keep the native PowerShell download progress visible, without verbose logging.
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $file
        $signature = Get-AuthenticodeSignature -FilePath $file
        if ($signature.Status -ne 'Valid') {
            throw "Installer signature could not be validated ($($signature.Status)): $url"
        }
        Write-Host '       Installing (Windows may ask for administrator approval)...'
        & $install $file
    } finally {
        Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
    }
    Refresh-ToolPath
}
function Check-InstallerExit([int]$code, [string]$name) {
    if ($code -in 1641,3010) { throw "$name needs a Windows restart. Restart and run this launcher again." }
    if ($code -ne 0) { throw "$name installer failed (exit code $code)." }
}
function Find-VS([switch]$WithCpp, [switch]$ModernOnly) {
    if (-not (Test-Path -LiteralPath $vswhere)) { return }
    $argsList = @('-latest','-products','*','-property','installationPath')
    if ($WithCpp) { $argsList += @('-requires',$vcComponent) }
    if ($ModernOnly) { $argsList += @('-version','[17.0,)') }
    & $vswhere @argsList | Select-Object -First 1
}
function Find-Clang([string]$vs) {
    if (Has-Tool 'clang++.exe') { return $true }
    if ($vs) {
        foreach ($rel in @('VC\Tools\Llvm\x64\bin','VC\Tools\Llvm\bin','VC\Tools\Llvm\ARM64\bin')) {
            $bin = Join-Path $vs $rel
            if (Test-Path -LiteralPath (Join-Path $bin 'clang++.exe')) {
                $env:Path = "$bin;$env:Path"
                return $true
            }
        }
    }
    return $false
}
function Has-WindowsSDK {
    $kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
    $reg = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' -ErrorAction SilentlyContinue
    if ($reg -and $reg.KitsRoot10) { $kits = $reg.KitsRoot10 }
    foreach ($version in @(Get-ChildItem -LiteralPath (Join-Path $kits 'Include') -Directory -ErrorAction SilentlyContinue)) {
        if ((Test-Path (Join-Path $version.FullName 'um\Windows.h')) -and
            (Test-Path (Join-Path $kits "Lib\$($version.Name)\um\x64\kernel32.lib")) -and
            (Test-Path (Join-Path $kits "Lib\$($version.Name)\ucrt\x64\ucrt.lib"))) { return $true }
    }
    return $false
}
function Run-Logged([string]$command, [string]$directory, [string]$log, [string]$activity, [switch]$ShowServiceProgress) {
    $fullLog = Join-Path $root $log
    $relativeLog = if ($directory -eq $root) { $log } else { '..\..\' + $log }
    # All command strings and log paths passed here are fixed, not user input.
    $process = New-Object Diagnostics.Process
    $process.StartInfo.FileName = $env:ComSpec
    $process.StartInfo.Arguments = "/d /c $command >$relativeLog 2>&1"
    $process.StartInfo.WorkingDirectory = $directory
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.CreateNoWindow = $true
    [void]$process.Start()
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $reported = 0
    $nextUpdate = 30
    do {
        $finished = $process.WaitForExit(1000)
        if ($ShowServiceProgress -and (Test-Path -LiteralPath $fullLog)) {
            $markers = @(Select-String -LiteralPath $fullLog -Pattern '^SERVICE_PROGRESS: ')
            while ($reported -lt $markers.Count) {
                Write-Host ('       ' + $markers[$reported].Line.Substring('SERVICE_PROGRESS: '.Length))
                $reported++
            }
        }
        if (-not $finished -and $clock.Elapsed.TotalSeconds -ge $nextUpdate) {
            Write-Host ('       {0}... ({1:hh\:mm\:ss} elapsed)' -f $activity, $clock.Elapsed)
            $nextUpdate += 30
        }
    } while (-not $finished)
    $process.Refresh()
    $exitCode = $process.ExitCode
    $process.Dispose()
    if ($exitCode -ne 0) {
        if (Test-Path -LiteralPath $fullLog) { Get-Content -LiteralPath $fullLog -Tail 45 | Write-Host }
        throw "$activity failed (exit code $exitCode). Full output: $log"
    }
    Write-Host ('       Done ({0:hh\:mm\:ss})' -f $clock.Elapsed)
}

try {
    $Host.UI.RawUI.WindowTitle = '007 Remastered - building the launcher'
    Write-Host "`n  007 Remastered launcher - build`n  ================================================`n"
    foreach ($file in @('launcher\electron\build_service.bat','launcher\electron\package.json')) {
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Project file missing: $file. Restore it from your project repository before building." }
    }
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    Write-Host '  [1/5] Checking build tools...'
    Refresh-ToolPath
    if (-not ((Has-Tool 'node.exe') -and (Has-Tool 'npm.cmd'))) {
        Write-Host '       Node.js / npm missing.'
        $nodeArch = switch ($arch) { 'AMD64' { 'x64' } 'ARM64' { 'arm64' } default { throw "Unsupported Windows architecture: $arch" } }
        $release = (Invoke-RestMethod -Uri 'https://nodejs.org/dist/index.json') | Where-Object { $_.lts -and $_.files -contains "win-$nodeArch-msi" } | Select-Object -First 1
        if (-not $release -or $release.version -notmatch '^v\d+\.\d+\.\d+$') { throw 'Could not find an official Node.js LTS installer.' }
        $version = $release.version
        Install-Official "https://nodejs.org/dist/$version/node-$version-$nodeArch.msi" '.msi' {
            param($file)
            $p = Start-Process -FilePath 'msiexec.exe' -ArgumentList "/i `"$file`" /passive /norestart" -Wait -PassThru
            Check-InstallerExit $p.ExitCode 'Node.js'
        }
    }
    if (-not ((Has-Tool 'node.exe') -and (Has-Tool 'npm.cmd'))) { throw 'Node.js / npm is still unavailable. Open a new terminal and try again.' }
    Write-Host "       Node.js $(& node.exe --version) / npm available."
    if (-not (Has-Tool 'git.exe')) {
        Write-Host '       Git missing.'
        $gitSuffix = switch ($arch) { 'AMD64' { '64-bit' } 'ARM64' { 'arm64' } default { throw "Unsupported Windows architecture: $arch" } }
        $release = Invoke-RestMethod -Uri 'https://api.github.com/repos/git-for-windows/git/releases/latest' -Headers @{'User-Agent'='007Remastered-build-launcher'}
        $asset = $release.assets | Where-Object { $_.name -match "^Git-[0-9][0-9A-Za-z.]*-$gitSuffix\.exe$" } | Select-Object -First 1
        if (-not $asset -or $asset.browser_download_url -notmatch '^https://github\.com/git-for-windows/git/releases/download/') { throw 'Could not find an official Git for Windows installer.' }
        Install-Official $asset.browser_download_url '.exe' {
            param($file)
            $p = Start-Process -FilePath $file -ArgumentList '/VERYSILENT /NORESTART /SUPPRESSMSGBOXES /SP-' -Wait -PassThru
            Check-InstallerExit $p.ExitCode 'Git'
        }
    }
    if (-not (Has-Tool 'git.exe')) { throw 'Git is still unavailable. Open a new terminal and try again.' }
    Write-Host "       $(& git.exe --version) available."

    Write-Host '       Game source will be packaged from the local project folders.'
    while (Get-Process -Name '007Remastered' -ErrorAction SilentlyContinue) {
        [void](Read-Host '  007Remastered.exe is running. Close it, then press Enter')
    }

    $vs = Find-VS -WithCpp
    $hasClang = Find-Clang $vs
    $hasSDK = Has-WindowsSDK
    if (-not ($vs -and $hasClang -and $hasSDK)) {
        Write-Host '       Missing Visual Studio C++ tools, Windows SDK or Clang.'
        $existing = Find-VS -WithCpp -ModernOnly
        if (-not $existing) { $existing = Find-VS -ModernOnly }
        # An older VS installation may not offer the current SDK/component IDs.
        if ($existing -and $existing -ne $vs) { $hasClang = Find-Clang $existing }
        if ($existing -and (Test-Path -LiteralPath $vsSetup)) {
            $components = @()
            if (-not $vs -or $existing -ne $vs) { $components += $vcComponent }
            if (-not $hasSDK) { $components += 'Microsoft.VisualStudio.Component.Windows11SDK.26100' }
            if (-not $hasClang) { $components += $clangComponents }
            $adds = ($components | ForEach-Object { "--add $_" }) -join ' '
            Write-Host '       Adding missing components to existing Visual Studio installation...'
            $p = Start-Process -FilePath $vsSetup -ArgumentList "modify --installPath `"$existing`" $adds --passive --norestart" -Verb RunAs -Wait -PassThru
            Check-InstallerExit $p.ExitCode 'Visual Studio'
        } else {
            Write-Host '       Setting up Visual Studio 2022 Build Tools (this may take a while).'
            Install-Official 'https://aka.ms/vs/17/release/vs_buildtools.exe' '.exe' {
                param($file)
                $options = '--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --add Microsoft.VisualStudio.Component.VC.Llvm.Clang --add Microsoft.VisualStudio.Component.VC.Llvm.ClangToolset --passive --norestart --wait'
                $p = Start-Process -FilePath $file -ArgumentList $options -Verb RunAs -Wait -PassThru
                Check-InstallerExit $p.ExitCode 'Visual Studio Build Tools'
            }
        }
        Refresh-ToolPath
        $vs = Find-VS -WithCpp
        if (-not ($vs -and (Find-Clang $vs) -and (Has-WindowsSDK))) {
            throw 'C++ tools, Windows SDK or Clang are still missing after setup. Check Visual Studio Installer and restart if required.'
        }
    }
    Write-Host '       Visual Studio C++, Windows SDK and Clang available.'
    New-Item -ItemType Directory -Path 'out\launcher\logs' -Force | Out-Null
    $electron = Join-Path $root 'launcher\electron'

    Write-Host "`n  [2/5] Building the launcher service (skipped when up to date)..."
    Run-Logged 'call launcher\electron\build_service.bat' $root 'out\launcher\logs\services.log' 'Building service' -ShowServiceProgress
    Write-Host "`n  [3/5] Getting the launcher's npm packages..."
    Run-Logged 'call npm install --no-audit --no-fund --loglevel=error' $electron 'out\launcher\logs\npm.log' 'Installing npm packages'
    Write-Host "`n  [4/5] Packing the source and making 007Remastered.exe..."
    foreach ($icon in @('games\nightfire\nf.ico', 'games\auf\auf.ico', 'games\eon\eon.ico',
                         'games\frwl\frwl.ico', 'games\rogueagent\ge.ico')) {
        if (-not (Test-Path -LiteralPath $icon -PathType Leaf)) {
            Write-Host "       No custom game icon: $icon"
        }
    }
    Run-Logged 'call npm run dist' $electron 'out\launcher\logs\packaging.log' 'Packaging launcher'
    Write-Host "`n  [5/5] Putting the launcher in this folder..."
    $artifact = 'out\launcher\package\007Remastered.exe'
    if (-not (Test-Path -LiteralPath $artifact -PathType Leaf)) { throw "The build did not produce $artifact. See out\launcher\logs\packaging.log." }
    Copy-Item -LiteralPath $artifact -Destination '007Remastered.exe' -Force
    Write-Host "`n  Done: $root\007Remastered.exe"
    Write-Host '  Games, saves and settings are kept in their game folders.'
    try {
        & choice.exe /c YN /n /m '  Create a desktop shortcut? [Y/N] '
        if ($LASTEXITCODE -eq 1) {
            $desktop = [Environment]::GetFolderPath('DesktopDirectory')
            if (-not $desktop -or -not (Test-Path -LiteralPath $desktop -PathType Container)) {
                throw 'The Windows desktop folder could not be found.'
            }
            $exe = Join-Path $root '007Remastered.exe'
            $link = Join-Path $desktop '007 Remastered.lnk'
            $shell = New-Object -ComObject WScript.Shell
            $shortcut = $shell.CreateShortcut($link)
            if ((Test-Path -LiteralPath $link) -and $shortcut.TargetPath -ine $exe) {
                throw "A different shortcut already exists at $link; it was not changed."
            }
            $shortcut.TargetPath = $exe
            $shortcut.WorkingDirectory = $root
            $shortcut.IconLocation = "$exe,0"
            $shortcut.Description = '007 Remastered launcher'
            $shortcut.Save()
            Write-Host "  Desktop shortcut created: $link"
        } elseif ($LASTEXITCODE -ne 2) {
            throw "Could not read the shortcut choice (exit code $LASTEXITCODE)."
        }
    } catch {
        Write-Host "  Shortcut not created: $($_.Exception.Message)" -ForegroundColor Yellow
    }
    if ($runAfter) { Start-Process -FilePath (Join-Path $root '007Remastered.exe') -WorkingDirectory $root }
    exit 0
} catch {
    Write-Host "`n  LAUNCHER BUILD FAILED: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
