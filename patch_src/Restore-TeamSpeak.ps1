# 还原为上一版：恢复界面层三个文件与主程序图标资源，个人配置不受影响
param([string]$ClientDirectory)
$ErrorActionPreference = 'Stop'
$arguments = @{ Mode = 'Restore' }
if ($ClientDirectory) { $arguments.ClientDirectory = $ClientDirectory }
& (Join-Path $PSScriptRoot 'Apply-TeamSpeak-Patch.ps1') @arguments
