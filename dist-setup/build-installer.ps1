# ============================================================
#  Regenera el instalador de Cats Mediaplayer.
#  Uso:  .\build-installer.ps1
#  Busca la app compilada en build\Release o build-check\RelWithDebInfo.
# ============================================================
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot          # raíz del repositorio
$pay  = Join-Path $PSScriptRoot 'payload'

$bin = @(
    (Join-Path $root 'build\Release'),
    (Join-Path $root 'build-check\RelWithDebInfo'),
    (Join-Path $root 'build\RelWithDebInfo')
) | Where-Object { Test-Path (Join-Path $_ 'CatsMediaplayerWeb.exe') } | Select-Object -First 1

if (!$bin) {
    throw "No encuentro la app compilada. Compila antes:`n  cmake -B build -S . -A x64 -DCMAKE_TOOLCHAIN_FILE=`$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake`n  cmake --build build --config Release"
}
Write-Host "Usando binarios de: $bin"

# 1. Payload limpio
if (Test-Path $pay) { Remove-Item $pay -Recurse -Force }
New-Item -ItemType Directory (Join-Path $pay 'assets') -Force | Out-Null
Copy-Item (Join-Path $bin 'CatsMediaplayerWeb.exe') $pay -Force
Copy-Item (Join-Path $bin '*.dll') $pay -Force
Copy-Item (Join-Path $bin 'assets\*') (Join-Path $pay 'assets') -Force

# 2. Arte (solo si falta)
$python = (Get-Command python -ErrorAction SilentlyContinue).Source
if (!$python) { $python = 'py' }

if (!(Test-Path (Join-Path $PSScriptRoot 'wizard-large.bmp'))) {
    Write-Host 'Generando arte del asistente...'
    & $python (Join-Path $PSScriptRoot 'make-installer-art.py')
}
if (!(Test-Path (Join-Path $PSScriptRoot 'wizard-back.bmp'))) {
    Write-Host 'Generando fondo del asistente...'
    & $python (Join-Path $PSScriptRoot 'make-installer-back.py')
}
if (!(Test-Path (Join-Path $PSScriptRoot 'welcome-banner.bmp'))) {
    Write-Host 'Generando portada...'
    & $python (Join-Path $PSScriptRoot 'make-welcome-art.py')
}

# 3. Compilar las dos variantes
$iscc = @(
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
    "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1

if (!$iscc) { throw 'No encuentro ISCC.exe. Instala Inno Setup 6.7 o superior: https://jrsoftware.org/isinfo.php' }

Push-Location $PSScriptRoot
try {
    Write-Host 'Compilando variante clara...'
    & $iscc 'CatsMediaplayer.iss' | Select-Object -Last 2
    if ($LASTEXITCODE -ne 0) { throw 'Fallo al compilar la variante clara' }

    Write-Host 'Compilando variante oscura...'
    & $iscc /DDARK=1 'CatsMediaplayer.iss' | Select-Object -Last 2
    if ($LASTEXITCODE -ne 0) { throw 'Fallo al compilar la variante oscura' }
}
finally { Pop-Location }

Get-ChildItem $PSScriptRoot -Filter '*.exe' |
    Select-Object Name, @{ n = 'MB'; e = { [math]::Round($_.Length / 1MB, 1) } } |
    Format-Table -AutoSize
