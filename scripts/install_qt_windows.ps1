param(
    [string]$QtRoot = "D:\Qt",
    [string]$QtVersion = "6.8.3"
)

$ErrorActionPreference = "Stop"

New-Item -ItemType Directory -Force -Path $QtRoot | Out-Null
python -m pip install --quiet aqtinstall
python -m aqt install-qt windows desktop $QtVersion win64_mingw -O $QtRoot
python -m aqt install-tool windows desktop tools_mingw1310 qt.tools.win64_mingw1310 -O $QtRoot
Write-Host "Qt $QtVersion and MinGW 13.10 installed to $QtRoot"
