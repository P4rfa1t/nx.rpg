@echo off
setlocal DisableDelayedExpansion
chcp 65001 >nul
set "NXRPG_SCAN_TOOL=%~dp0audit-interfaces.mjs"
set "NXRPG_SCAN_DIR=%~1"
pushd "%~dp0" || exit /b 2
powershell.exe -NoProfile -STA -Command "$ErrorActionPreference='Stop'; $node=Get-Command node.exe -CommandType Application -ErrorAction SilentlyContinue; if (!$node) {Write-Host '请先安装 Node.js 22 或更新版本，再运行检查。';exit 2}; $dir=$env:NXRPG_SCAN_DIR; if (!$dir) {Add-Type -AssemblyName System.Windows.Forms; $pick=New-Object System.Windows.Forms.FolderBrowserDialog; $pick.Description='选择已解压的 MV/MZ 游戏根目录或 www 目录'; $pick.ShowNewFolderButton=$false; if ($pick.ShowDialog() -ne 'OK') {exit 0}; $dir=$pick.SelectedPath}; & $node.Source $env:NXRPG_SCAN_TOOL $dir --summary; exit $LASTEXITCODE"
set "rc=%errorlevel%"
popd
if "%~1"=="" pause
exit /b %rc%
