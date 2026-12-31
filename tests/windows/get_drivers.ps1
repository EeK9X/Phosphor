# Software drivers for the OpenGL and Vulkan tests on GitHub's Windows machines, which have none. For these tests only:
# nothing here goes into Phosphor. Both versions were approved by hand; don't change them without asking.
#   get_drivers.ps1 <folder>   makes <folder>\mesa (x64\ and x86\) and <folder>\loader\vulkan-1.dll (32-bit in x86\)
param([string]$dir)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
New-Item -ItemType Directory $dir -Force | Out-Null
$dir = (Resolve-Path $dir).Path

# Mesa's software driver, a build by pal1000 (Mesa publishes no Windows files)
$file = "$dir\mesa.7z"
Invoke-WebRequest 'https://github.com/pal1000/mesa-dist-win/releases/download/26.3.3/mesa3d-26.3.3-release-msvc.7z' -OutFile $file
$got = (Get-FileHash $file -Algorithm SHA256).Hash
if ($got -ne '13e1eac06eae95235d9fc539479e76249aae620073db2a9f3724c25a4d92f48c') { "FAIL Mesa's file has SHA-256 $got"; exit 1 }
7z x -y $file "-o$dir\mesa" x64 x86 | Select-Object -Last 3
Remove-Item $file

# Khronos' Vulkan loader, built from its source: vulkan-sdk-1.4.370.0
$source = "$dir\loader-source"
$commit = '664d675319b3b59671709f9af46563ac65a51e6b'
git init -q $source
git -C $source fetch -q --depth 1 https://github.com/KhronosGroup/Vulkan-Loader $commit
if ($LASTEXITCODE) { "FAIL the Vulkan loader's source"; exit 1 }
git -C $source checkout -q FETCH_HEAD
foreach ($to in @('x64', "$dir\loader"), @('Win32', "$dir\loader\x86")) {
    $build = "$source\build-$($to[0])"
    cmake -S $source -B $build -A $to[0] -D UPDATE_DEPS=ON -D "UPDATE_DEPS_DIR=$build-deps" -D BUILD_TESTS=OFF | Select-Object -Last 3
    cmake --build $build --config Release --parallel | Select-Object -Last 3
    New-Item -ItemType Directory $to[1] -Force | Out-Null
    Copy-Item (Get-ChildItem $build -Recurse -Filter vulkan-1.dll | Select-Object -First 1).FullName $to[1]
}
Remove-Item $source -Recurse -Force
Get-ChildItem "$dir\mesa\x64", "$dir\mesa\x86", "$dir\loader", "$dir\loader\x86" -File | ForEach-Object { "$($_.Length) $($_.FullName.Substring($dir.Length))" }
