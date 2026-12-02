$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent
$release = Join-Path $projectRoot 'build/Release'
$destination = Join-Path $projectRoot 'dist/FaceSecurity'
New-Item -ItemType Directory -Force $destination,"$destination/models","$destination/docs","$destination/licenses" | Out-Null
Copy-Item "$release/FaceSecurity.exe" $destination -Force
Copy-Item "$release/*.dll" $destination -Force
foreach ($folder in @('platforms','styles','imageformats','generic','networkinformation','tls','fonts')) {
 if (Test-Path "$release/$folder") { Copy-Item "$release/$folder" $destination -Recurse -Force }
}
Copy-Item "$projectRoot/models/*.onnx" "$destination/models" -Force
Copy-Item "$projectRoot/models/*.json" "$destination/models" -Force
Copy-Item "$projectRoot/README.md" $destination -Force
Copy-Item "$projectRoot/docs/*.md","$projectRoot/docs/*.example.json" "$destination/docs" -Force
foreach ($folder in @('validation','validation-v2','validation-v3','validation-v4','validation-v5','validation-v6','validation-v7','validation-v8','validation-v9')) {
 if (Test-Path "$projectRoot/docs/$folder") { Copy-Item "$projectRoot/docs/$folder" "$destination/docs" -Recurse -Force }
}
Copy-Item "$projectRoot/licenses/*" "$destination/licenses" -Recurse -Force
$redistRoot = 'C:/Program Files/Microsoft Visual Studio/18/Community/VC/Redist/MSVC'
if (Test-Path $redistRoot) {
 $crt = Get-ChildItem "$redistRoot/*/x64/Microsoft.VC145.CRT" -Directory | Sort-Object FullName -Descending | Select-Object -First 1
 if ($crt) { Copy-Item "$($crt.FullName)/*.dll" $destination -Force }
}
Write-Output "Portable folder: $destination"
