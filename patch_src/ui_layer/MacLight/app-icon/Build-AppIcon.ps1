# 由 client.svg 重新生成各尺寸 PNG 与 client.ico（需要 MSVC 与 Qt 5.15.2 msvc2019_64）
param([string]$QtDirectory = 'C:\Qt\5.15.2\msvc2019_64', [string]$EnvironmentScript = 'C:\BuildTools\VC\Auxiliary\Build\vcvarsall.bat')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
if (Test-Path -LiteralPath $installer) { $env:PATH = $installer + ';' + $env:PATH }
$lines = & $env:ComSpec /d /s /c ('""' + $EnvironmentScript + '" x64 >nul && set"')
foreach ($line in $lines) { $i = $line.IndexOf('='); if ($i -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $i), $line.Substring($i + 1), 'Process') } }
$build = Join-Path $env:TEMP ('ts3-appicon-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$exe = Join-Path $build 'Build-AppIcon.exe'
$arguments = @('/nologo', '/O2', '/MD', '/EHsc', '/std:c++17', '/utf-8', '/DQT_NO_DEBUG', "/I$QtDirectory\include", "/I$QtDirectory\include\QtCore", "/I$QtDirectory\include\QtGui", "/I$QtDirectory\include\QtSvg",
    (Join-Path $here 'Build-AppIcon.cpp'), "/Fo$build\", "/Fe$exe", '/link', '/NOLOGO', '/SUBSYSTEM:CONSOLE', "/LIBPATH:$QtDirectory\lib", 'Qt5Core.lib', 'Qt5Gui.lib', 'Qt5Svg.lib')
& cl.exe @arguments | Out-Null
if ($LASTEXITCODE -ne 0) { throw '图标生成工具编译失败。' }
$env:PATH = (Join-Path $QtDirectory 'bin') + ';' + $env:PATH
& $exe (Join-Path $here 'client.svg') $here
if ($LASTEXITCODE -ne 0) { throw "图标生成失败，退出码 $LASTEXITCODE" }
Remove-Item -LiteralPath $build -Recurse -Force
Write-Host '已生成 client.ico 与各尺寸 PNG。'
