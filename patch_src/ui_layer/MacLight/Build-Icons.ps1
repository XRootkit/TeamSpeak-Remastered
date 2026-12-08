[CmdletBinding()]
param(
    [string]$NodePath = 'node.exe',
    [string]$QtDirectory,
    [string]$EnvironmentScript,
    [string]$PluginDirectory
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false)
if (-not (Get-Command $NodePath -ErrorAction SilentlyContinue)) { throw '找不到 Node.js，请通过 -NodePath 指定开发工具完整路径。' }
$generator = Join-Path $PSScriptRoot 'Build-Icons.cjs'
$temporaryTools = Join-Path $env:TEMP 'codex-ts3-v7-native-tools-20261030'
if (-not $EnvironmentScript -and (-not $env:INCLUDE -or -not $env:LIB)) { $EnvironmentScript = Join-Path $temporaryTools 'msvc-env.ps1' }
if ($EnvironmentScript) {
    if (-not (Test-Path -LiteralPath $EnvironmentScript -PathType Leaf)) { throw '未找到用于生成高清图标的编译环境。' }
    . $EnvironmentScript
}
if (-not $QtDirectory) { $QtDirectory = Join-Path $temporaryTools 'qt\5.15.2\msvc2019_64' }
if (-not $PluginDirectory) { $PluginDirectory = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..\teamspeak')) }
foreach ($required in @('imageformats\qsvg.dll', 'platforms\qwindows.dll')) {
    if (-not (Test-Path -LiteralPath (Join-Path $PluginDirectory $required) -PathType Leaf)) { throw ('高清图标渲染缺少 Qt 插件：' + $required) }
}
$compiler = Get-Command 'cl.exe' -ErrorAction SilentlyContinue
if (-not $compiler) { throw '未找到 MSVC 编译器，无法直接从 SVG 生成高清 PNG。' }
$buildDirectory = Join-Path $env:TEMP ('ts3-v10-icon-renderer-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $buildDirectory -Force | Out-Null
$renderer = Join-Path $buildDirectory 'Render-Icons.exe'
$arguments = @('/nologo', '/O2', '/MT', '/EHsc', '/std:c++17', '/utf-8', '/DQT_NO_DEBUG', '/DQT_GUI_LIB', '/DQT_CORE_LIB')
foreach ($includeDirectory in @('include', 'include\QtCore', 'include\QtGui')) { $arguments += '/I' + (Join-Path $QtDirectory $includeDirectory) }
$arguments += @((Join-Path $PSScriptRoot 'Render-Icons.cpp'), ('/Fo' + $buildDirectory + '\'), ('/Fe' + $renderer), '/link', '/NOLOGO', '/INCREMENTAL:NO', ('/LIBPATH:' + (Join-Path $QtDirectory 'lib')), 'Qt5Gui.lib', 'Qt5Core.lib')
& $compiler.Source @arguments
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $renderer -PathType Leaf)) { throw '高清图标渲染工具编译失败。' }
$env:PATH = $PluginDirectory + ';' + (Join-Path $QtDirectory 'bin') + ';' + $env:PATH
& $NodePath $generator --renderer $renderer --plugins $PluginDirectory
if ($LASTEXITCODE -ne 0) { throw '图标资源构建失败。' }
Write-Output '已生成独立 SVG、两倍高清 PNG 与 MacLightIcons.zip。'
