# ============================================================
#  Regenera el instalador de Cats Mediaplayer.
#  Uso:  .\build-installer.ps1
#  Toma la app compilada de ..\build-check\RelWithDebInfo
# ============================================================
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot          # C:\DEV\CatsMediaplayerWeb - Copy
$bin  = Join-Path $root 'build-check\RelWithDebInfo'
$pay  = Join-Path $PSScriptRoot 'payload'

if (!(Test-Path (Join-Path $bin 'CatsMediaplayerWeb.exe'))) {
    throw "No encuentro el build en $bin. Compila antes: cmake --build build-check --config RelWithDebInfo"
}

# 1. Payload limpio
if (Test-Path $pay) { Remove-Item $pay -Recurse -Force }
New-Item -ItemType Directory (Join-Path $pay 'assets') -Force | Out-Null
Copy-Item (Join-Path $bin 'CatsMediaplayerWeb.exe') $pay -Force
Copy-Item (Join-Path $bin '*.dll') $pay -Force
Copy-Item (Join-Path $bin 'assets\*') (Join-Path $pay 'assets') -Force

# 2. Arte (solo si falta)
$art = Join-Path $PSScriptRoot 'wizard-large.bmp'
if (!(Test-Path $art)) {
    Write-Host 'Generando arte del asistente...'
    & python (Join-Path $PSScriptRoot 'make-installer-art.py')
}
if (!(Test-Path (Join-Path $PSScriptRoot 'wizard-back.bmp'))) {
    Write-Host 'Generando fondo del asistente...'
    & python (Join-Path $PSScriptRoot 'make-installer-back.py')
}

# 3. Compilar las dos variantes
$iscc = @(
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
    "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1

if (!$iscc) { throw 'No encuentro ISCC.exe (Inno Setup 6).' }

Push-Location $PSScriptRoot
try {
    Write-Host 'Compilando variante normal...'
    & $iscc 'CatsMediaplayer.iss' | Select-Object -Last 2
    if ($LASTEXITCODE -ne 0) { throw 'Fallo al compilar la variante normal' }

    Write-Host 'Compilando variante oscura...'
    & $iscc /DDARK=1 'CatsMediaplayer.iss' | Select-Object -Last 2
    if ($LASTEXITCODE -ne 0) { throw 'Fallo al compilar la variante oscura' }
}
finally { Pop-Location }

Get-ChildItem $PSScriptRoot -Filter '*.exe' |
    Select-Object Name, @{ n = 'MB'; e = { [math]::Round($_.Length / 1MB, 1) } } |
    Format-Table -AutoSize
