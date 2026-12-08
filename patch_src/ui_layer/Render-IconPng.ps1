# 编译 Render-IconPng 并把指定 SVG 渲染成 @2x PNG（需要 MSVC 与 Qt 5.15.2 msvc2019_64）
# 示例：.\Render-IconPng.ps1 -Pairs @('MacLight\icons\away.svg=MacLight\icons\away@2x.png')
param([Parameter(Mandatory = $true)][string[]]$Pairs, [int]$Size = 32,
    [string]$QtDirectory = 'C:\Qt\5.15.2\msvc2019_64', [string]$EnvironmentScript = 'C:\BuildTools\VC\Auxiliary\Build\vcvarsall.bat')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
if (Test-Path -LiteralPath $installer) { $env:PATH = $installer + ';' + $env:PATH }
$lines = & $env:ComSpec /d /s /c ('""' + $EnvironmentScript + '" x64 >nul && set"')
foreach ($line in $lines) { $i = $line.IndexOf('='); if ($i -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $i), $line.Substring($i + 1), 'Process') } }
$build = Join-Path $env:TEMP ('ts3-iconpng-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$exe = Join-Path $build 'Render-IconPng.exe'
$arguments = @('/nologo', '/O2', '/MD', '/EHsc', '/std:c++17', '/utf-8', '/DQT_NO_DEBUG', "/I$QtDirectory\include", "/I$QtDirectory\include\QtCore", "/I$QtDirectory\include\QtGui", "/I$QtDirectory\include\QtSvg",
    (Join-Path $here 'Render-IconPng.cpp'), "/Fo$build\", "/Fe$exe", '/link', '/NOLOGO', '/SUBSYSTEM:CONSOLE', "/LIBPATH:$QtDirectory\lib", 'Qt5Core.lib', 'Qt5Gui.lib', 'Qt5Svg.lib')
& cl.exe @arguments | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'PNG 渲染工具编译失败。' }
$env:PATH = (Join-Path $QtDirectory 'bin') + ';' + $env:PATH
$env:QT_QPA_PLATFORM = 'offscreen'
foreach ($pair in $Pairs) {
    $parts = $pair -split '=', 2
    $svg = Join-Path $here $parts[0]; $png = Join-Path $here $parts[1]
    & $exe $svg $png $Size
    if ($LASTEXITCODE -ne 0) { throw "渲染失败：$($parts[0])，退出码 $LASTEXITCODE" }
    Write-Host "已生成 $($parts[1])"
}
Remove-Item -LiteralPath $build -Recurse -Force
