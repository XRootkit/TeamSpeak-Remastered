param(
    [string]$QtDirectory,
    [string]$CompilerPath,
    [string]$EnvironmentScript,
    [Alias('Output')]
    [string]$OutputPath
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($OutputPath)) { $OutputPath = Join-Path $PSScriptRoot '..\..\..\teamspeak_3.7.13\ui_layer\MacLightUi.dll' }

function Import-CompilerEnvironment {
    param([Parameter(Mandatory = $true)][string]$ScriptPath)
    $resolvedScript = (Resolve-Path -LiteralPath $ScriptPath).Path
    $extension = [IO.Path]::GetExtension($resolvedScript).ToLowerInvariant()
    if ($extension -eq '.ps1') {
        . $resolvedScript
        return
    }
    if ($extension -ne '.bat' -and $extension -ne '.cmd') {
        throw '环境脚本必须为 PowerShell 脚本或 Visual Studio 批处理脚本。'
    }
    $extraArguments = ''
    switch ([IO.Path]::GetFileName($resolvedScript).ToLowerInvariant()) {
        'vcvarsall.bat' { $extraArguments = ' x64' }
        'vsdevcmd.bat' { $extraArguments = ' -arch=x64 -host_arch=x64' }
    }
    $commandText = '""' + $resolvedScript + '"' + $extraArguments + ' >nul && set"'
    $environmentLines = & $env:ComSpec /d /s /c $commandText
    if ($LASTEXITCODE -ne 0) {
        throw ('编译环境脚本执行失败，退出码：' + $LASTEXITCODE)
    }
    foreach ($line in $environmentLines) {
        $separator = $line.IndexOf('=')
        if ($separator -gt 0) {
            [Environment]::SetEnvironmentVariable($line.Substring(0, $separator), $line.Substring($separator + 1), 'Process')
        }
    }
}

try {
    # 已配置的开发者环境优先；本轮临时工具包仅作为可选的自动发现位置。
    if (-not $EnvironmentScript -and (-not $env:INCLUDE -or -not $env:LIB)) {
        $temporaryEnvironment = Join-Path $env:TEMP 'codex-ts3-v7-native-tools-20261030\msvc-env.ps1'
        if (Test-Path -LiteralPath $temporaryEnvironment -PathType Leaf) {
            $EnvironmentScript = $temporaryEnvironment
        }
    }
    if ($EnvironmentScript) {
        Import-CompilerEnvironment -ScriptPath $EnvironmentScript
    }

    if (-not $CompilerPath) {
        $compilerCommand = Get-Command 'cl.exe' -ErrorAction SilentlyContinue
        if ($compilerCommand) { $CompilerPath = $compilerCommand.Source }
    }
    if ($CompilerPath -and (Test-Path -LiteralPath $CompilerPath -PathType Container)) {
        $CompilerPath = Join-Path $CompilerPath 'cl.exe'
    }
    if (-not $CompilerPath -or -not (Test-Path -LiteralPath $CompilerPath -PathType Leaf)) {
        throw '未找到 MSVC 编译器。请在 x64 Native Tools Command Prompt 中运行，或通过 -CompilerPath 和 -EnvironmentScript 指定编译环境。'
    }
    $CompilerPath = (Resolve-Path -LiteralPath $CompilerPath).Path
    $env:PATH = (Split-Path -Parent $CompilerPath) + ';' + $env:PATH
    if (-not $env:INCLUDE -or -not $env:LIB) {
        throw '未配置 Windows SDK 与 MSVC 的 INCLUDE、LIB 环境变量，请先加载 Visual Studio x64 开发者环境。'
    }

    if (-not $QtDirectory -and $env:QTDIR) { $QtDirectory = $env:QTDIR }
    if (-not $QtDirectory) {
        $qmakeCommand = Get-Command 'qmake.exe' -ErrorAction SilentlyContinue
        if ($qmakeCommand) { $QtDirectory = Split-Path -Parent (Split-Path -Parent $qmakeCommand.Source) }
    }
    if (-not $QtDirectory -or -not (Test-Path -LiteralPath $QtDirectory -PathType Container)) {
        throw '未找到 Qt 开发目录，请通过 -QtDirectory 指定 Qt 5.15.2 MSVC2019 64 位开发包。'
    }
    $qtRoot = (Resolve-Path -LiteralPath $QtDirectory).Path
    foreach ($requiredFile in @('include\QtCore\qglobal.h', 'include\QtWidgets\qapplication.h', 'lib\Qt5Core.lib', 'lib\Qt5Gui.lib', 'lib\Qt5Widgets.lib')) {
        if (-not (Test-Path -LiteralPath (Join-Path $qtRoot $requiredFile) -PathType Leaf)) {
            throw ('Qt 开发包缺少必要文件：' + $requiredFile)
        }
    }

    $sourcePath = Join-Path $PSScriptRoot 'UiLayer.cpp'
    if (-not (Test-Path -LiteralPath $sourcePath -PathType Leaf)) { throw '未找到原生 UI 模块源文件 UiLayer.cpp。' }
    $outputFile = [IO.Path]::GetFullPath($OutputPath)
    $clientExecutable = Join-Path (Split-Path -Parent (Split-Path -Parent $outputFile)) 'ts3client_win64.exe'
    if (Test-Path -LiteralPath $clientExecutable -PathType Leaf) {
        foreach ($process in @(Get-Process -Name 'ts3client_win64' -ErrorAction SilentlyContinue)) {
            if (-not $process.Path -or [string]::Equals($process.Path,$clientExecutable,[StringComparison]::OrdinalIgnoreCase)) { throw '请先完全退出目标客户端，再重新构建展示模块。' }
        }
    }
    $buildDirectory = Join-Path $env:TEMP ('ts3-maclight-native-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $buildDirectory -Force | Out-Null
    New-Item -ItemType Directory -Path (Split-Path -Parent $outputFile) -Force | Out-Null

    # SDK 与标准库沿用开发者环境；这里只附加匹配客户端版本的 Qt 头文件和导入库。
    $arguments = @('/nologo', '/LD', '/O2', '/MT', '/EHsc', '/std:c++17', '/Zc:__cplusplus', '/utf-8', '/DQT_NO_DEBUG', '/DQT_WIDGETS_LIB', '/DQT_GUI_LIB', '/DQT_CORE_LIB', '/DWIN32_LEAN_AND_MEAN', '/DNOMINMAX')
    foreach ($includeDirectory in @('include', 'include\QtCore', 'include\QtGui', 'include\QtWidgets', 'include\QtCore\5.15.2', 'include\QtCore\5.15.2\QtCore', 'include\QtGui\5.15.2', 'include\QtGui\5.15.2\QtGui', 'include\QtWidgets\5.15.2', 'include\QtWidgets\5.15.2\QtWidgets', 'include\QtSql', 'mkspecs\win32-msvc')) {
        $arguments += '/I' + (Join-Path $qtRoot $includeDirectory)
    }
    $arguments += @(
        $sourcePath,
        (Join-Path $PSScriptRoot 'UiDisplay.cpp'),
        (Join-Path $PSScriptRoot 'StatusIconAppearance.cpp'),
        (Join-Path $PSScriptRoot 'DpiBootstrap.cpp'),
        (Join-Path $PSScriptRoot 'UserListAppearance.cpp'),
        (Join-Path $PSScriptRoot 'NativeAvatar.cpp'),
        (Join-Path $PSScriptRoot 'PresentationLayout.cpp'),
        (Join-Path $PSScriptRoot 'WorkspaceLayout.cpp'),
        (Join-Path $PSScriptRoot 'ThemeEngine.cpp'),
        (Join-Path $PSScriptRoot 'ReadableText.cpp'),
        (Join-Path $PSScriptRoot 'StatusBadgeIcons.cpp'),
        (Join-Path $PSScriptRoot 'CompactProfileAppearance.cpp'),
        (Join-Path $PSScriptRoot 'ConversationActions.cpp'),
        (Join-Path $PSScriptRoot 'ToolbarPopup.cpp'),
        (Join-Path $PSScriptRoot 'InfoIconAppearance.cpp'),
        (Join-Path $PSScriptRoot 'SurfaceAppearance.cpp'),
        (Join-Path $PSScriptRoot 'FocusHierarchyAppearance.cpp'),
        (Join-Path $PSScriptRoot 'ShadowRasterizer.cpp'),
        (Join-Path $PSScriptRoot 'FrostedRasterizer.cpp'),
        (Join-Path $PSScriptRoot 'FrostedMaterial.cpp'),
        (Join-Path $PSScriptRoot 'FrostedMotion.cpp'),
        (Join-Path $PSScriptRoot 'FrostedCaret.cpp'),
        (Join-Path $PSScriptRoot 'FrostedControlMotion.cpp'),
        (Join-Path $PSScriptRoot 'BackgroundAppearance.cpp'),
        (Join-Path $PSScriptRoot 'SettingsAppearance.cpp'),
        (Join-Path $PSScriptRoot 'BookmarkAppearance.cpp'),
        (Join-Path $PSScriptRoot 'BookmarkData.cpp'),
        (Join-Path $PSScriptRoot 'VoiceMode.cpp'),
        (Join-Path $PSScriptRoot 'ConfigImport.cpp'),
        (Join-Path $PSScriptRoot 'LocalizationAppearance.cpp'),
        ('/Fo' + $buildDirectory + '\'),
        ('/Fd' + (Join-Path $buildDirectory 'Compiler.pdb')),
        ('/Fe' + $outputFile),
        '/link', '/NOLOGO', '/MACHINE:X64', '/DYNAMICBASE', '/NXCOMPAT', '/INCREMENTAL:NO', '/MANIFEST:NO',
        ('/LIBPATH:' + (Join-Path $qtRoot 'lib')),
        ('/IMPLIB:' + (Join-Path $buildDirectory 'MacLightUi.lib')),
        ('/PDB:' + (Join-Path $buildDirectory 'MacLightUi.pdb')),
        'Qt5Widgets.lib', 'Qt5Gui.lib', 'Qt5Core.lib', 'Qt5Svg.lib', 'Qt5Sql.lib', 'kernel32.lib', 'user32.lib', 'gdi32.lib',
        'dwmapi.lib', 'comctl32.lib', 'uxtheme.lib', 'shell32.lib', 'ole32.lib', 'advapi32.lib'
    )
    # 开发期探针：仅在设置环境变量 MACLIGHT_DEV_PROBE 时编入，正式构建不包含
    if ($env:MACLIGHT_DEV_PROBE) {
        $at = [Array]::IndexOf($arguments, ('/Fo' + $buildDirectory + '\'))
        $arguments = @($arguments[0], '/DMACLIGHT_DEV_PROBE') + $arguments[1..($at - 1)] + @((Join-Path $PSScriptRoot 'DevProbe.cpp')) + $arguments[$at..($arguments.Count - 1)]
        Write-Warning '开发构建：已编入开发期探针 DevProbe.cpp，不可用于发布。'
    }
    & $CompilerPath @arguments
    if ($LASTEXITCODE -ne 0) { throw ('编译器返回失败退出码：' + $LASTEXITCODE) }
    if (-not (Test-Path -LiteralPath $outputFile -PathType Leaf)) { throw '编译器未生成预期的原生模块。' }
    Write-Output ('已生成原生 UI 模块：' + $outputFile)
    Write-Output ('构建中间文件保存在临时目录：' + $buildDirectory)
} catch {
    throw ('原生 UI 模块构建失败：' + $_.Exception.Message)
}
