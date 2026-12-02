<#
 FaceLock local build. Produces dist\FaceLock-Setup.exe.

 Run in a normal PowerShell window:   .\build.ps1
 Missing tools (Git, CMake, Visual Studio C++ Build Tools, Inno Setup) are installed automatically with winget
 unless you pass -NoInstall. Everything else (vcpkg, OpenCV, models) is fetched into .deps\ and the repo.

 Options:  -NoInstall      do not install missing tools, just report them
           -SkipTests      skip automated tests
           -SkipInstaller  stop after compiling
           -SignThumbprint <thumbprint of a code-signing certificate in your cert store>
#>
param([switch]$NoInstall, [switch]$SkipTests, [switch]$SkipInstaller, [string]$SignThumbprint = '')
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location $root

function Refresh-Path {
    $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
}
function Have($cmd) { return [bool](Get-Command $cmd -ErrorAction SilentlyContinue) }
function Winget-Install($id, $extra = @()) {
    if ($NoInstall) { throw "Missing dependency '$id'. Re-run without -NoInstall or install it manually." }
    if (-not (Have 'winget')) { throw "winget is not available. Install '$id' manually (App Installer from the Microsoft Store provides winget)." }
    Write-Host "==> Installing $id ..." -ForegroundColor Cyan
    & winget install --id $id -e --silent --accept-package-agreements --accept-source-agreements @extra
    Refresh-Path
}

# ---- 1. tools -------------------------------------------------------------
if (-not (Have 'git'))   { Winget-Install 'Git.Git' }
if (-not (Have 'cmake')) { Winget-Install 'Kitware.CMake'; $cm = "$env:ProgramFiles\CMake\bin"; if (Test-Path $cm) { $env:Path += ";$cm" } }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
function Find-VS {
    if (-not (Test-Path $vswhere)) { return $null }
    return & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
$vs = Find-VS
if (-not $vs) {
    Winget-Install 'Microsoft.VisualStudio.2022.BuildTools' @('--override', '--wait --quiet --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended')
    $vs = Find-VS
    if (-not $vs) { throw 'Visual Studio C++ build tools were not found after installation (a reboot may be required).' }
}
$isccCandidates = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe")
$iscc = $isccCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc -and -not $SkipInstaller) {
    Winget-Install 'JRSoftware.InnoSetup'
    $iscc = $isccCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw 'Inno Setup 6 was not found after installation.' }
}

# ---- 2. MSVC environment (x64) ---------------------------------------------
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
cmd /c "`"$vcvars`" >nul && set" | ForEach-Object { if ($_ -match '^(.*?)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] } }

# ---- 3. vcpkg -----------------------------------------------------------------
$vcpkg = if ($env:VCPKG_ROOT -and (Test-Path "$env:VCPKG_ROOT\vcpkg.exe")) { $env:VCPKG_ROOT } else { Join-Path $root '.deps\vcpkg' }
if (-not (Test-Path "$vcpkg\vcpkg.exe")) {
    if (-not (Test-Path $vcpkg)) { git clone --depth 1 https://github.com/microsoft/vcpkg $vcpkg }
    & "$vcpkg\bootstrap-vcpkg.bat" -disableMetrics
}

# ---- 4. models (SHA-256 verified) ---------------------------------------------
& "$root\scripts\Get-Models.ps1"

# ---- 5. compile -----------------------------------------------------------------
Write-Host '==> Configuring (first run builds OpenCV; this can take 20-40 minutes) ...' -ForegroundColor Cyan
cmake -S . -B build -A x64 -DCMAKE_TOOLCHAIN_FILE="$vcpkg\scripts\buildsystems\vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static
if ($LASTEXITCODE) { throw 'CMake configure failed' }
cmake --build build --config Release --parallel
if ($LASTEXITCODE) { throw 'Build failed' }

# ---- 6. tests ---------------------------------------------------------------------
if (-not $SkipTests) {
    $isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if (-not $isAdmin) { Write-Warning 'Not elevated: the Windows self-test (CNG/ACL) needs administrator rights and will prompt or fail. Portable tests still run.' }
    ctest --test-dir build -C Release --output-on-failure
    if ($LASTEXITCODE) { throw 'Automated tests failed' }
}
if ($SkipInstaller) { Write-Host 'Compiled. Binaries are in build\out\Release'; exit 0 }

# ---- 7. optional signing ------------------------------------------------------------
if ($SignThumbprint) {
    $signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" | Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $signtool) { throw 'signtool.exe not found (install the Windows SDK).' }
    foreach ($f in 'FaceLockProvider.dll', 'FaceLockAuth.exe', 'FaceLock.exe') {
        & $signtool.FullName sign /sha1 $SignThumbprint /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 "build\out\Release\$f"
        if ($LASTEXITCODE) { throw "Signing $f failed" }
    }
}

# ---- 8. installer + checksum ---------------------------------------------------------
& $iscc "$root\installer\FaceLock.iss"
if ($LASTEXITCODE) { throw 'Inno Setup failed' }
if ($SignThumbprint) {
    & $signtool.FullName sign /sha1 $SignThumbprint /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 "$root\dist\FaceLock-Setup.exe"
}
$h = (Get-FileHash "$root\dist\FaceLock-Setup.exe" -Algorithm SHA256).Hash.ToLower()
"$h  FaceLock-Setup.exe" | Out-File -Encoding ascii "$root\dist\FaceLock-Setup.exe.sha256"
Write-Host "`nBuilt:  $root\dist\FaceLock-Setup.exe`nSHA-256: $h" -ForegroundColor Green
