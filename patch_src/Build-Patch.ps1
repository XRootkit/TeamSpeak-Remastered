# 重建 3.7.13 界面层与程序图标并登记补丁清单（需要 MSVC 14.29、Windows SDK、Qt 5.15.2 msvc2019_64、Node.js）
# 示例：
#   .\patch_src\Build-Patch.ps1 -QtDirectory 'C:\Qt\5.15.2\msvc2019_64' `
#       -CompilerPath 'C:\BuildTools\VC\Tools\MSVC\14.29.30133\bin\Hostx64\x64\cl.exe' `
#       -EnvironmentScript 'C:\BuildTools\VC\Auxiliary\Build\vcvarsall.bat'
[CmdletBinding()]
param([string]$QtDirectory, [string]$RccPath, [string]$CompilerPath, [string]$EnvironmentScript, [string]$BaselineDirectory)
$ErrorActionPreference = 'Stop'
$patchRoot = $PSScriptRoot
$releaseRoot = Split-Path -Parent $patchRoot
$version = '3.7.13'
$previousVersion = '3.7.12'
$runtimeName = "teamspeak_$version"
$runtime = Join-Path $releaseRoot $runtimeName
$files = @('ts3client_win64.exe', 'ui_layer\MacLightUi.dll', 'ui_layer\MacLight.rcc', 'ui_layer\MacLight\icons\MacLightIcons.zip')
# 还原基线为上一版；主程序图标资源以上一版主程序为输入重建
if (-not $BaselineDirectory) {
    # 按版本号查找上一版发布目录（发布目录名为 Patch_<日期>_v<版本号>，日期可能不同）
    $previousRelease = Get-ChildItem -LiteralPath (Split-Path -Parent $releaseRoot) -Directory -Filter "Patch_*_v$previousVersion" | Sort-Object Name | Select-Object -Last 1
    if (-not $previousRelease) { throw "找不到上一版发布目录 Patch_*_v$previousVersion，请用 -BaselineDirectory 指定。" }
    $BaselineDirectory = Join-Path $previousRelease.FullName "teamspeak_$previousVersion"
}
$installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
if (Test-Path -LiteralPath $installer) { $env:PATH = $installer + ';' + $env:PATH }
if (-not $RccPath -and $QtDirectory) { $RccPath = Join-Path $QtDirectory 'bin\rcc.exe' }

# 1. 编译到临时目录，不直接写运行目录
$stage = Join-Path $env:TEMP ('ts3-ui-3713-build-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $stage | Out-Null
$layer = Join-Path $patchRoot 'ui_layer'
& node (Join-Path $layer 'Refresh-StatusResources.cjs')
if ($LASTEXITCODE -ne 0) { throw '状态图标资源校验或封装失败。' }
& (Join-Path $layer 'native\Build-Native.ps1') -QtDirectory $QtDirectory -CompilerPath $CompilerPath -EnvironmentScript $EnvironmentScript -OutputPath (Join-Path $stage 'ui_layer\MacLightUi.dll')
& (Join-Path $layer 'Build-Resources.ps1') -RccPath $RccPath -OutputDirectory (Join-Path $stage 'ui_layer')
# 程序图标：只替换主程序中的图标资源，业务代码逐字节不变
& (Join-Path $patchRoot 'Build-ClientIcon.ps1') -InputExecutable (Join-Path $BaselineDirectory 'ts3client_win64.exe') -OutputPath (Join-Path $stage 'ts3client_win64.exe')

# 重复构建时，先按旧清单把运行目录还原为上一版；否则新清单会把上次构建的文件视为未知内容而拒绝覆盖
$applyScript = Join-Path $patchRoot 'Apply-TeamSpeak-Patch.ps1'
if (Test-Path -LiteralPath (Join-Path $patchRoot 'patch-manifest.json')) {
    & $applyScript -Mode Verify | Out-Null
    if ($LASTEXITCODE -eq 0) { & $applyScript -Mode Restore | Out-Null }
    else { Write-Warning '运行目录状态为混合或损坏，跳过预先还原；请先运行 Apply-TeamSpeak-Patch.ps1 -Mode Verify 检查。' }
}

# 2. 登记新载荷与上一版基线
$payload = Join-Path $patchRoot 'payload'
$baseline = Join-Path $patchRoot 'baseline_previous'
$entries = @()
foreach ($file in $files) {
    $built = Join-Path $stage $file
    if (-not (Test-Path -LiteralPath $built)) { throw "构建产物缺失：$file" }
    $target = Join-Path $payload $file
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath $built -Destination $target -Force
    $baseTarget = Join-Path $baseline $file
    $source = Join-Path $BaselineDirectory $file
    if (-not (Test-Path -LiteralPath $source)) { throw "找不到上一版基线文件：$source" }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $baseTarget) | Out-Null
    Copy-Item -LiteralPath $source -Destination $baseTarget -Force
    $entries += [ordered]@{
        path = $file
        sha256 = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant()
        baselineSha256 = (Get-FileHash -LiteralPath $baseTarget -Algorithm SHA256).Hash.ToLowerInvariant()
    }
}
$manifest = [ordered]@{
    formatVersion = 5
    release = Split-Path -Leaf $releaseRoot
    version = $version
    previousVersion = $previousVersion
    runtimeDirectory = $runtimeName
    scope = '替换界面层三个文件与主程序图标资源；主程序业务代码、真实通信版本 3.6.2、音频、网络、权限与配置读取不变'
    files = $entries
}
[IO.File]::WriteAllText((Join-Path $patchRoot 'patch-manifest.json'), ($manifest | ConvertTo-Json -Depth 5), (New-Object Text.UTF8Encoding $false))
Remove-Item -LiteralPath $stage -Recurse -Force

# 3. 应用到本发布目录的运行目录
& (Join-Path $patchRoot 'Apply-TeamSpeak-Patch.ps1') -Mode Apply

# 4. 打包可直接使用的客户端：发布目录下生成 teamspeak_<版本号>.tar（不压缩，最外层为运行目录），方便直接复制使用。
#    整个发布目录不再打 zip。
$runtimeTar = Join-Path $releaseRoot "$runtimeName.tar"
if (Test-Path -LiteralPath $runtimeTar) { Remove-Item -LiteralPath $runtimeTar -Force }
& tar.exe -cf $runtimeTar -C $releaseRoot $runtimeName
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $runtimeTar)) { throw "客户端打包失败：$runtimeTar" }
$packed = @(& tar.exe -tf $runtimeTar | Where-Object { $_ -and -not $_.EndsWith('/') }).Count
$expected = @(Get-ChildItem -LiteralPath $runtime -Recurse -File).Count
if ($packed -ne $expected) { throw "客户端打包文件数不一致：包内 $packed 个，运行目录 $expected 个" }
Write-Output ("已生成客户端包：{0}（{1} 个文件，{2:N1} MB）" -f $runtimeTar, $packed, ((Get-Item -LiteralPath $runtimeTar).Length / 1MB))
