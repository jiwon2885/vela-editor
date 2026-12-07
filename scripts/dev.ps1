<#
.SYNOPSIS
  Windows developer entry point: configure, build, test, run.

.DESCRIPTION
  Loads the MSVC environment, then runs CMake with the windows-release preset.
  Non-ASCII project paths break FFmpeg's MSYS build and some tools, so by default
  the source is accessed through an ASCII junction and build output lives in an
  ASCII directory. Override with -SourceDir / -BuildRoot.

.EXAMPLE
  ./scripts/dev.ps1 build      # configure (first time) + build
  ./scripts/dev.ps1 test       # build + run all tests
  ./scripts/dev.ps1 run        # build + launch the app
  ./scripts/dev.ps1 smoke      # launch the app headless-ish and quit after 3 s
#>
param(
    [ValidateSet('configure', 'build', 'test', 'run', 'smoke', 'clean')]
    [string]$Command = 'build',
    [string]$SourceDir = 'E:\dev\vela-src',
    [string]$BuildRoot = 'E:\dev\vela-build',
    [string]$QtDir = 'E:\dev\Qt\6.10.3\msvc2022_64',
    [string]$VcpkgRoot = 'E:\dev\vcpkg',
    [string]$Preset = 'windows-release',
    # Release-only dependencies halve the local FFmpeg build (the app is built RelWithDebInfo).
    [string]$Triplet = 'x64-windows-release',
    [int]$Jobs = 3   # caps parallel compiles to keep memory use moderate on 16 GB machines
)
$ErrorActionPreference = 'Stop'

function Import-MsvcEnv {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) { return }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = $null
    if (Test-Path $vswhere) { $vs = & $vswhere -latest -products * -property installationPath }
    $vcvars = if ($vs) { Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat' } else { $null }
    if (-not $vcvars -or -not (Test-Path $vcvars)) {
        $vcvars = Get-ChildItem "${env:ProgramFiles(x86)}\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat", `
            "$env:ProgramFiles\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat" -ErrorAction SilentlyContinue |
            Select-Object -First 1 -ExpandProperty FullName
    }
    if (-not $vcvars) { throw 'Visual Studio C++ build tools not found' }
    $env:PATH = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:PATH"  # vcvars calls vswhere
    cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2]) }
    }
    # vcvars points VCPKG_ROOT at Visual Studio's bundled vcpkg: restore ours (pinned baseline).
    $env:VCPKG_ROOT = $VcpkgRoot
    # Prefer the standalone CMake/Ninja (newer than VS's bundled copies) even if PATH is stale.
    $ninja = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\Ninja-build.Ninja*" -Filter ninja.exe -Recurse -ErrorAction SilentlyContinue |
        Select-Object -First 1
    $extra = @("$env:ProgramFiles\CMake\bin")
    if ($ninja) { $extra += $ninja.DirectoryName }
    $env:PATH = ($extra -join ';') + ";$env:PATH"
}

$binDir = Join-Path $BuildRoot $Preset
$env:VCPKG_ROOT = $VcpkgRoot
$env:VCPKG_MAX_CONCURRENCY = "$Jobs"
$env:PATH = "$QtDir\bin;$env:PATH"

function Invoke-Configure {
    Import-MsvcEnv
    cmake -S $SourceDir -B $binDir --preset $Preset `
        "-DCMAKE_TOOLCHAIN_FILE=$VcpkgRoot\scripts\buildsystems\vcpkg.cmake" `
        "-DCMAKE_PREFIX_PATH=$QtDir" `
        "-DVCPKG_INSTALLED_DIR=$BuildRoot\vcpkg_installed" `
        "-DVCPKG_TARGET_TRIPLET=$Triplet"
    if ($LASTEXITCODE) { throw 'configure failed' }
}

function Invoke-Build {
    Import-MsvcEnv
    if (-not (Test-Path "$binDir\CMakeCache.txt")) { Invoke-Configure }
    cmake --build $binDir --parallel $Jobs
    if ($LASTEXITCODE) { throw 'build failed' }
    # Make the app runnable from the build tree: Qt and FFmpeg DLLs next to the exe.
    $bin = Join-Path $binDir 'bin'
    if (Test-Path "$bin\Chan.exe") {
        & "$QtDir\bin\windeployqt.exe" --no-translations --no-compiler-runtime --no-opengl-sw "$bin\Chan.exe" | Out-Null
        # Headless tools/tests (CLI titles, offscreen GUI tests) need the offscreen platform.
        Copy-Item "$QtDir\plugins\platforms\qoffscreen.dll" "$bin\platforms\" -Force
    }
    Copy-Item "$BuildRoot\vcpkg_installed\$Triplet\bin\*.dll" $bin -Force
}

switch ($Command) {
    'configure' { Invoke-Configure }
    'build' { Invoke-Build }
    'test' {
        Invoke-Build
        ctest --test-dir $binDir --output-on-failure --timeout 600
        if ($LASTEXITCODE) { throw 'tests failed' }
    }
    'run' { Invoke-Build; & "$binDir\bin\Chan.exe" }
    'smoke' {
        Invoke-Build
        $p = Start-Process "$binDir\bin\Chan.exe" -ArgumentList '--smoke-test', '3000' -PassThru -Wait
        if ($p.ExitCode -ne 0) { throw "smoke test exited with $($p.ExitCode)" }
        Write-Host 'smoke test passed'
    }
    'clean' { Remove-Item -Recurse -Force $binDir -ErrorAction SilentlyContinue }
}
