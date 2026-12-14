<#
.SYNOPSIS
    Builds the portable MultiSeat desktop package (native Win32 app + service).
.DESCRIPTION
    Downloads the self-contained MultiSeat service release (cached under
    native-ui\build\cache), builds the native Win32 app with CMake and assembles
    dist\MultiSeat-Portable\ plus dist\MultiSeat-Portable.zip.

    There is no installer: unzip the package anywhere and run MultiSeat.App.exe.
.PARAMETER Version
    Release tag of the service payload. Default v0.6.28.
.PARAMETER SkipDownload
    Fail instead of downloading when the cached service zip is missing.
.PARAMETER Configuration
    CMake configuration for the native app. Default Release.
#>
param(
    [string]$Version = "v0.6.28",
    [switch]$SkipDownload,
    [string]$Configuration = "Release"
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
$NativeDir = Join-Path $RepoRoot "native-ui"
$BuildDir = Join-Path $NativeDir "build"
$CacheDir = Join-Path $BuildDir "cache"
$DistDir = Join-Path $RepoRoot "dist"
$StageDir = Join-Path $DistDir "MultiSeat-Portable"
$ZipName = "multiseat-windows-x64.zip"
$CacheZip = Join-Path $CacheDir $ZipName
$Url = "https://github.com/vibesoftwarecoder/MultiSeat/releases/download/$Version/$ZipName"

function Find-CMake {
    $cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @(
        "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return $c }
    }
    throw "No se encontró cmake.exe. Instala CMake o Visual Studio con las herramientas de C++."
}

# 1. Service payload (self-contained release zip)
New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null
if (-not (Test-Path $CacheZip)) {
    if ($SkipDownload) { throw "No está el zip del servicio en $CacheZip y se pidió -SkipDownload." }
    Write-Host "Descargando el servicio $Version ..."
    Invoke-WebRequest -Uri $Url -OutFile $CacheZip -UseBasicParsing
}

# 2. Build the native app
$CMake = Find-CMake
Write-Host "Configurando la app nativa ..."
& $CMake -S $NativeDir -B $BuildDir -A x64 | Out-Host
if ($LASTEXITCODE -ne 0) { throw "CMake configure falló." }

Write-Host "Compilando la app nativa ..."
& $CMake --build $BuildDir --config $Configuration | Out-Host
if ($LASTEXITCODE -ne 0) { throw "La compilación falló." }

$Exe = Join-Path $BuildDir "bin\$Configuration\MultiSeat.App.exe"
if (-not (Test-Path $Exe)) { throw "No se generó $Exe" }

# 3. Assemble the portable package
if (Test-Path $StageDir) { Remove-Item $StageDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

Write-Host "Extrayendo el servicio ..."
Expand-Archive -Path $CacheZip -DestinationPath (Join-Path $StageDir "service") -Force

Copy-Item $Exe (Join-Path $StageDir "MultiSeat.App.exe")
Copy-Item (Join-Path $RepoRoot "scripts") (Join-Path $StageDir "scripts") -Recurse
Copy-Item (Join-Path $RepoRoot "prerequisites") (Join-Path $StageDir "prerequisites") -Recurse

@"
MultiSeat Portable
==================
1. Descomprime esta carpeta donde quieras.
2. Ejecuta MultiSeat.App.exe (pedirá permisos de administrador al arrancar el backend).
3. La app arranca el servicio portable y muestra la interfaz.

- service\ contiene el backend self-contained (no necesita .NET instalado).
- scripts\ y prerequisites\ son los scripts oficiales, usados por la sección Instalación.
- Configuración de la app: %APPDATA%\MultiSeat\native-ui.json (API key cifrada con DPAPI).
"@ | Set-Content -Path (Join-Path $StageDir "README-PORTABLE.txt") -Encoding UTF8

# 4. Zip
$ZipOut = Join-Path $DistDir "MultiSeat-Portable.zip"
if (Test-Path $ZipOut) { Remove-Item $ZipOut -Force }
Write-Host "Creando $ZipOut ..."
Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $ZipOut -CompressionLevel Optimal

Write-Host ""
Write-Host "Listo:"
Write-Host "  Carpeta: $StageDir"
Write-Host "  Zip:     $ZipOut"
