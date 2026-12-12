# 构建 TeamSpeak Remastered 发布产物：win64 压缩包 + 安装程序（作者 @Rootkit）
# 用法：.\installer\Build-Installer.ps1 -ClientDirectory <已应用补丁的 teamspeak_<版本> 目录> -OutputDirectory <输出目录>
# 只需要 Windows 自带的 .NET Framework 4.x 编译器 csc.exe，不需要额外安装工具。
param(
    [Parameter(Mandatory)][string]$ClientDirectory,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$Version = '3.7.11'
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

$client = (Resolve-Path -LiteralPath $ClientDirectory).Path
if (-not (Test-Path (Join-Path $client 'ts3client_win64.exe'))) { throw "客户端目录中找不到 ts3client_win64.exe：$client" }
# 发布前确认客户端目录里没有任何用户数据
$personal = Get-ChildItem -LiteralPath $client -Recurse -Force -File | Where-Object { $_.Name -match '^(settings\.db|.*\.ts3_identity|.*\.dmp)$' -or $_.FullName -match '\\(config|logs|chats|cache|crashdumps)\\' }
if ($personal) { throw ('客户端目录中发现疑似用户数据，已停止：' + (($personal | Select-Object -First 5 | ForEach-Object FullName) -join '; ')) }

New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$out = (Resolve-Path -LiteralPath $OutputDirectory).Path
$name = "TeamSpeak-Remastered-$Version"
$zipPath = Join-Path $out "$name-win64.zip"
$setupPath = Join-Path $out "$name-Setup.exe"

# 1. 压缩包：最外层为 TeamSpeak-Remastered-<版本>/
$stage = Join-Path $env:TEMP ('tsr-stage-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $stage | Out-Null
try {
    Copy-Item -LiteralPath $client -Destination (Join-Path $stage $name) -Recurse
    if (Test-Path $zipPath) { Remove-Item $zipPath }
    [IO.Compression.ZipFile]::CreateFromDirectory((Join-Path $stage $name), $zipPath, [IO.Compression.CompressionLevel]::Optimal, $true)
} finally { Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue }
Write-Output ("已生成压缩包：{0}（{1:N1} MB）" -f $zipPath, ((Get-Item $zipPath).Length / 1MB))

# 2. 安装程序：编译 Setup.cs，再把压缩包附加到 exe 末尾
$csc = Get-ChildItem "$env:WINDIR\Microsoft.NET\Framework64\v4*\csc.exe" | Sort-Object FullName | Select-Object -Last 1
if (-not $csc) { throw '找不到 .NET Framework 4.x 的 csc.exe' }
$framework = Split-Path $csc.FullName
$icon = Join-Path $PSScriptRoot 'setup.ico'
$manifest = Join-Path $PSScriptRoot 'setup.manifest'
$bare = Join-Path $env:TEMP ('tsr-setup-' + [Guid]::NewGuid().ToString('N') + '.exe')
& $csc.FullName /nologo /target:winexe /optimize+ /codepage:65001 "/out:$bare" "/win32icon:$icon" "/win32manifest:$manifest" `
    "/reference:$framework\System.IO.Compression.dll" "/reference:$framework\System.IO.Compression.FileSystem.dll" `
    /reference:System.Windows.Forms.dll /reference:System.Drawing.dll (Join-Path $PSScriptRoot 'Setup.cs')
if ($LASTEXITCODE -ne 0) { throw "安装程序编译失败（csc 退出码 $LASTEXITCODE）" }
try {
    $zipLength = (Get-Item $zipPath).Length
    $target = [IO.File]::Create($setupPath)
    try {
        foreach ($part in @($bare, $zipPath)) { $source = [IO.File]::OpenRead($part); try { $source.CopyTo($target) } finally { $source.Dispose() } }
        $tail = [BitConverter]::GetBytes([long]$zipLength) + [Text.Encoding]::ASCII.GetBytes('TSRPKG01')
        $target.Write($tail, 0, $tail.Length)
    } finally { $target.Dispose() }
} finally { Remove-Item $bare -ErrorAction SilentlyContinue }
Write-Output ("已生成安装程序：{0}（{1:N1} MB）" -f $setupPath, ((Get-Item $setupPath).Length / 1MB))
Get-FileHash $zipPath, $setupPath -Algorithm SHA256 | ForEach-Object { '{0}  {1}' -f $_.Hash.ToLowerInvariant(), (Split-Path $_.Path -Leaf) }
