param([string]$Generator = 'Visual Studio 18 2026')
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent
$cmake = Join-Path $projectRoot 'deps/build-tools/cmake/data/bin/cmake.exe'
if (!(Test-Path $cmake -ErrorAction SilentlyContinue)) {
 $cmake = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
}
$ctest = Join-Path (Split-Path $cmake) 'ctest.exe' 
& $cmake -S $projectRoot -B "$projectRoot/build" -G $Generator -A x64 "-DCMAKE_PREFIX_PATH=$projectRoot/deps/Qt/6.8.3/msvc2022_64" "-DOpenCV_DIR=$projectRoot/deps/opencv/build/x64/vc16/lib"
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
& $cmake --build "$projectRoot/build" --config Release --parallel 4
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
$release = Join-Path $projectRoot 'build/Release'
Copy-Item "$projectRoot/deps/opencv/build/x64/vc16/bin/opencv_world4100.dll" $release -Force
$ErrorActionPreference = 'Continue' # Qt optional translation warnings are not deployment failures.
& "$projectRoot/deps/Qt/6.8.3/msvc2022_64/bin/windeployqt.exe" --release --no-translations --no-opengl-sw --no-system-d3d-compiler "$release/FaceSecurity.exe"
$qtExit = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if ($qtExit -ne 0) { throw 'Qt deployment failed' }
& $ctest --test-dir "$projectRoot/build" -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
