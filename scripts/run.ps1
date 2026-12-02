$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $projectRoot 'dist/FaceSecurity/FaceSecurity.exe'
if (!(Test-Path $exe)) { $exe = Join-Path $projectRoot 'build/Release/FaceSecurity.exe' }
if (!(Test-Path $exe)) { throw 'Build first: scripts/build.ps1' }
& $exe --models "$projectRoot/models"
