$ErrorActionPreference='Stop'
Set-Location $PSScriptRoot
$deps="$PSScriptRoot/vendor"
$ninja=(Get-ChildItem "$env:USERPROFILE/AppData/Local/Microsoft/WinGet/Packages/Ninja-build*/ninja.exe" | Select-Object -First 1).FullName
$llvm='C:/Program Files/LLVM/bin'
cmake "-DCMAKE_RC_COMPILER=$llvm/llvm-rc.exe" -S . -B release -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" "-DCMAKE_C_COMPILER=$llvm/clang-cl.exe" "-DCMAKE_CXX_COMPILER=$llvm/clang-cl.exe" "-DFETCHCONTENT_SOURCE_DIR_SAFETYHOOK=$deps/safetyhook-src" "-DFETCHCONTENT_SOURCE_DIR_ZYDIS=$deps/zydis-src" -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE) {exit 1}
cmake --build release -j 6
if ($LASTEXITCODE) {exit 1}
ctest --test-dir release --output-on-failure
exit $LASTEXITCODE
