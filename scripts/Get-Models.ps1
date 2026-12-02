<#
 Downloads the AI models (and the small test images) listed in models\models.lock.json and VERIFIES their
 SHA-256. Exits non-zero if any file is missing or does not match, so a tampered model can never be packaged.
#>
param([switch]$SkipTestData)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$lock = Get-Content (Join-Path $root 'models\models.lock.json') -Raw | ConvertFrom-Json

function Get-Verified($item, $destDir) {
    New-Item -ItemType Directory -Force $destDir | Out-Null
    $dest = Join-Path $destDir $item.name
    if ((Test-Path $dest) -and ((Get-FileHash $dest -Algorithm SHA256).Hash -ieq $item.sha256)) {
        Write-Host "OK (cached)  $($item.name)"; return
    }
    foreach ($url in $item.urls) {
        for ($try = 1; $try -le 3; $try++) {
            try {
                Write-Host "Downloading $($item.name) ($url) attempt $try"
                Invoke-WebRequest -Uri $url -OutFile $dest -UseBasicParsing
                $h = (Get-FileHash $dest -Algorithm SHA256).Hash
                if ($h -ieq $item.sha256) { Write-Host "OK (verified) $($item.name)  sha256=$h"; return }
                Write-Warning "Hash mismatch for $($item.name): got $h"
                Remove-Item $dest -Force
            } catch { Write-Warning $_.Exception.Message; Start-Sleep -Seconds (2 * $try) }
        }
    }
    throw "Could not obtain a verified copy of $($item.name)"
}

foreach ($m in $lock.models) { Get-Verified $m (Join-Path $root 'models') }
if (-not $SkipTestData) { foreach ($t in $lock.testdata) { Get-Verified $t (Join-Path $root 'tests\data') } }
Write-Host "All files verified."
