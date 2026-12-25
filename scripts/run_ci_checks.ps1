param(
    [string]$Preset = "windows-mingw-desktop"
)

$ErrorActionPreference = "Stop"

if ($Preset -eq "windows-mingw-desktop") {
    $env:PATH = "D:\Qt\Tools\mingw1310_64\bin;D:\Qt\6.8.3\mingw_64\bin;" + $env:PATH
}

cmake --preset $Preset -DCHRONOVAULT_WARNINGS_AS_ERRORS=ON
cmake --build --preset $Preset
ctest --preset $Preset
