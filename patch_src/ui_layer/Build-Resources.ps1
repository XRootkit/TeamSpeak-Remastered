param(
    [string]$RccPath,
    [string]$ThemeDirectory,
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($ThemeDirectory)) { $ThemeDirectory = Join-Path $PSScriptRoot 'MacLight' }
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) { $OutputDirectory = Join-Path $PSScriptRoot '..\..\teamspeak_3.7.11\ui_layer' }
$themeRoot = (Resolve-Path -LiteralPath $ThemeDirectory).Path.TrimEnd('\', '/')
$outputRoot = [IO.Path]::GetFullPath($OutputDirectory)
$clientExecutable = Join-Path (Split-Path -Parent $outputRoot) 'ts3client_win64.exe'
if (Test-Path -LiteralPath $clientExecutable -PathType Leaf) {
    foreach ($process in @(Get-Process -Name 'ts3client_win64' -ErrorAction SilentlyContinue)) {
        if (-not $process.Path -or [string]::Equals($process.Path,$clientExecutable,[StringComparison]::OrdinalIgnoreCase)) { throw '请先完全退出目标客户端，再重新构建 UI 资源。' }
    }
}
$temporaryTools = Join-Path $env:TEMP 'codex-ts3-v7-native-tools-20261030'

# 优先使用显式指定的工具，其次查找现有工具和本轮临时 Qt 开发包。
if (-not $RccPath) {
    $command = Get-Command 'rcc.exe' -ErrorAction SilentlyContinue
    if ($command) {
        $RccPath = $command.Source
    } else {
        $RccPath = Join-Path $temporaryTools 'qt\5.15.2\msvc2019_64\bin\rcc.exe'
        $temporaryEnvironment = Join-Path $temporaryTools 'msvc-env.ps1'
        if (Test-Path -LiteralPath $temporaryEnvironment -PathType Leaf) {
            . $temporaryEnvironment
        }
    }
}
if (-not (Test-Path -LiteralPath $RccPath -PathType Leaf)) {
    throw '未找到 Qt 5.15 的 rcc.exe，请通过 -RccPath 指定官方 Qt 开发包中的资源编译器。'
}

$requiredFiles = @('main.qss', 'chat.css', 'theme.json', 'skin-version.json', 'layout-lock.json', 'raster-manifest.json', 'icons\icon-manifest.json', 'icons\MacLightIcons.zip')
foreach ($name in $requiredFiles) {
    if (-not (Test-Path -LiteralPath (Join-Path $themeRoot $name) -PathType Leaf)) {
        throw ('主题缺少必要文件：' + $name)
    }
}
$extensions = @('.qss', '.css', '.json', '.svg', '.png', '.txt', '.ini')
$files = @(
    Get-Item -LiteralPath (Join-Path $themeRoot 'main.qss'), (Join-Path $themeRoot 'chat.css'), (Join-Path $themeRoot 'theme.json'), (Join-Path $themeRoot 'skin-version.json'), (Join-Path $themeRoot 'layout-lock.json'), (Join-Path $themeRoot 'raster-manifest.json')
    foreach ($directory in @('icons', 'controls', 'app-icon')) {
        $resourceDirectory = Join-Path $themeRoot $directory
        if (Test-Path -LiteralPath $resourceDirectory -PathType Container) {
            Get-ChildItem -LiteralPath $resourceDirectory -Recurse -File | Where-Object { $extensions -contains $_.Extension.ToLowerInvariant() }
        }
    }
) | Sort-Object FullName -Unique

# 所有构建中间文件均放入临时目录，资源别名仅使用独立主题命名空间。
$buildDirectory = Join-Path $env:TEMP ('ts3-maclight-rcc-' + $PID)
New-Item -ItemType Directory -Path $buildDirectory -Force | Out-Null
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$qrcPath = Join-Path $buildDirectory 'MacLight.qrc'
$temporaryRcc = Join-Path $buildDirectory 'MacLight.rcc'
$lines = [Collections.Generic.List[string]]::new()
$lines.Add('<?xml version="1.0" encoding="UTF-8"?>')
$lines.Add('<RCC><qresource prefix="/maclight">')
foreach ($file in $files) {
    $relativePath = $file.FullName.Substring($themeRoot.Length + 1).Replace('\', '/')
    $alias = [Security.SecurityElement]::Escape($relativePath)
    $source = [Security.SecurityElement]::Escape($file.FullName)
    $lines.Add(('  <file alias="{0}">{1}</file>' -f $alias, $source))
}
$lines.Add('</qresource></RCC>')
[IO.File]::WriteAllLines($qrcPath, $lines, [Text.UTF8Encoding]::new($false))
& $RccPath -binary -compress 6 -o $temporaryRcc $qrcPath
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $temporaryRcc -PathType Leaf)) {
    throw ('Qt 资源编译失败，退出码：' + $LASTEXITCODE)
}

# 原生图标管理器读取独立 ZIP；其余样式与矢量图统一包含于 RCC，避免运行包重复。
$externalRoot = Join-Path $outputRoot 'MacLight'
New-Item -ItemType Directory -Path (Join-Path $externalRoot 'icons') -Force | Out-Null
# 原生图标管理器读取真实 ZIP 路径，单独复制，避免只注册 RCC 而回退旧图标。
Copy-Item -LiteralPath (Join-Path $themeRoot 'icons\MacLightIcons.zip') -Destination (Join-Path $externalRoot 'icons\MacLightIcons.zip') -Force
$outputRcc = Join-Path $outputRoot 'MacLight.rcc'
Copy-Item -LiteralPath $temporaryRcc -Destination $outputRcc -Force
Write-Output ('已编译独立主题资源：' + $outputRcc)
Write-Output ('资源文件数：' + $files.Count)
Write-Output ('原生图标包目录：' + $externalRoot)
