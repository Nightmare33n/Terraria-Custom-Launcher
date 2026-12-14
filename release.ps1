# Publica una version de Terraria Custom Launcher en GitHub Releases.
# Uso:  .\release.ps1            (usa la version de WinUI\Updater.h)
#       .\release.ps1 -Draft     (crea el release como borrador)
# Requiere GitHub CLI (gh) con sesion iniciada: gh auth login
param([switch]$Draft)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$version = (Select-String -Path "$root\WinUI\Updater.h" -Pattern 'kAppVersion = L"([0-9.]+)"').Matches[0].Groups[1].Value
if (-not $version) { throw 'No encontre kAppVersion en WinUI\Updater.h' }
$tag = "v$version"
Write-Host "Version $version"

# 1. Compilar y pasar las pruebas rapidas
Push-Location "$root\WinUI"
& powershell -NoProfile -ExecutionPolicy Bypass -File build-lowprio.ps1
if ($LASTEXITCODE -ne 0) { throw 'La compilacion fallo' }
$out = "$root\WinUI\selftest-release.txt"
& powershell -NoProfile -ExecutionPolicy Bypass -File test-lowprio.ps1 -Filter '-server_' -Out $out
if ($LASTEXITCODE -ne 0) { Get-Content $out; throw 'Las pruebas fallaron' }
Pop-Location

# 2. Empaquetar (solo los archivos de la app; nada de datos del usuario)
$name = "TerrariaCustomLauncher-$tag-win-x64"
$dist = "$root\releases\$version"
if (Test-Path $dist) { Remove-Item -LiteralPath $dist -Recurse -Force }
New-Item -ItemType Directory -Path "$dist\$name" | Out-Null
Copy-Item -Path "$root\WinUI\bin\*" -Destination "$dist\$name" -Recurse -Force
Get-ChildItem -LiteralPath "$dist\$name" -Recurse -File | Where-Object { $_.Name -eq 'servidor.ini' -or $_.Extension -in '.log','.pdb' } | ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force }
$zip = "$dist\$name.zip"
Compress-Archive -Path "$dist\$name\*" -DestinationPath $zip
$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLower()
"$hash  $name.zip" | Set-Content -LiteralPath "$zip.sha256" -Encoding ascii -NoNewline
Write-Host "Paquete: $zip ($hash)"

# 3. Instalador (Inno Setup 6)
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw 'No encontre Inno Setup 6 (ISCC.exe)' }
& $iscc /Q "$root\installer.iss" "/DAppVersion=$version"
if ($LASTEXITCODE -ne 0) { throw 'El instalador no se pudo compilar' }
$setup = "$dist\TerrariaCustomLauncher-$tag-Setup.exe"
Write-Host "Instalador: $setup"

# 4. Publicar
$notes = "$root\docs\releases\$tag.md"
$ghArgs = @('release', 'create', $tag, $zip, "$zip.sha256", $setup, '--title', "Terraria Custom Launcher $version", '--repo', 'Nightmare33n/Terraria-Custom-Launcher')
if (Test-Path $notes) { $ghArgs += @('--notes-file', $notes) } else { $ghArgs += @('--generate-notes') }
if ($Draft) { $ghArgs += '--draft' }
& gh @ghArgs
if ($LASTEXITCODE -ne 0) { throw 'gh release create fallo (gh instalado y con sesion iniciada?)' }
Write-Host "Publicado $tag"
