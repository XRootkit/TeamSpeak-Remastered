[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$TargetPath,
    [string]$ReportPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$sourceHash = '32df4e23877e33e43e2ace0b206e16714e2b93b6dae60e0ece2d84a6b6abe256'
$resultHash = '07a7ffc9a6622884639978193f60d42ba9e95c0c34082d6fd9c47fa7b85c0ad9'
$sourceHeaderHash = 'ce96cd3e1608594cd296104e57911b6cc3d1779228dba057f39beb203d9fbdd2'
$resultHeaderHash = '8d16efaedb8d10b9da9d3698e8b108132a635ddbaf235e0e9095b36fab62cc72'
$expectedLength = 24635904
$tailOffset = 0x177E9C0
$tailRva = 0x17979C0

# 仅允许修改 TEMP 中的固定基线暂存文件，不访问原版、旧版、注册表或个人配置。
# 汇编源逐条说明同一段机器码；不需要汇编器或 SDK 即可重现已审计的候选。
if ($null -eq ('TeamSpeakUserConfigDefaultImage' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
public static class TeamSpeakUserConfigDefaultImage {
    [StructLayout(LayoutKind.Sequential)]
    public struct Information {
        public uint Attributes;
        public System.Runtime.InteropServices.ComTypes.FILETIME Creation;
        public System.Runtime.InteropServices.ComTypes.FILETIME Access;
        public System.Runtime.InteropServices.ComTypes.FILETIME Write;
        public uint Volume, SizeHigh, SizeLow, Links, IndexHigh, IndexLow;
    }
    [DllImport("kernel32.dll", SetLastError=true)]
    private static extern bool GetFileInformationByHandle(SafeFileHandle handle, out Information information);
    [DllImport("imagehlp.dll", SetLastError=true)]
    private static extern IntPtr CheckSumMappedFile(IntPtr address, uint length, out uint previous, out uint checksum);
    public static void RequireSingleLink(SafeFileHandle handle) {
        Information information;
        if (!GetFileInformationByHandle(handle, out information)) throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        if (information.Links != 1) throw new InvalidOperationException("暂存文件不能具有硬链接。");
    }
    public static uint Checksum(byte[] bytes) {
        GCHandle handle=GCHandle.Alloc(bytes, GCHandleType.Pinned);
        try {
            uint previous, checksum;
            if (CheckSumMappedFile(handle.AddrOfPinnedObject(), (uint)bytes.Length, out previous, out checksum)==IntPtr.Zero)
                throw new InvalidOperationException("无法计算 PE 校验和。");
            return checksum;
        } finally { handle.Free(); }
    }
    public static void RequireOnlyChanges(byte[] original, byte[] candidate, int[] starts, int[] lengths) {
        if (original.Length != candidate.Length) throw new InvalidOperationException("候选文件长度发生变化。");
        for (int i=0; i<original.Length; i++) {
            if (original[i]==candidate[i]) continue;
            bool allowed=false;
            for (int j=0; j<starts.Length; j++) if (i>=starts[j] && i<starts[j]+lengths[j]) { allowed=true; break; }
            if (!allowed) throw new InvalidOperationException("候选修改越出审计范围，文件偏移："+i.ToString("X"));
        }
    }
}
'@
}

function Get-ConfigImageHash {
    param([byte[]]$Bytes)
    $algorithm = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($algorithm.ComputeHash($Bytes))).Replace('-', '').ToLowerInvariant() }
    finally { $algorithm.Dispose() }
}

function Convert-ConfigHex {
    param([string]$Hex)
    if ($Hex.Length % 2 -ne 0 -or $Hex -notmatch '\A[0-9a-fA-F]*\z') { throw '机器码十六进制格式无效。' }
    $bytes = New-Object byte[] ($Hex.Length / 2)
    for ($index=0; $index -lt $bytes.Length; $index++) { $bytes[$index] = [Convert]::ToByte($Hex.Substring($index*2,2),16) }
    return ,$bytes
}

function Get-ConfigHex {
    param([byte[]]$Bytes, [int]$Offset, [int]$Length)
    return ([BitConverter]::ToString($Bytes,$Offset,$Length)).Replace('-', '').ToLowerInvariant()
}

function Assert-ConfigBytes {
    param([byte[]]$Bytes, [int]$Offset, [byte[]]$Expected, [string]$Name)
    if ($Offset -lt 0 -or $Offset+$Expected.Length -gt $Bytes.Length) { throw "$Name 超出文件范围。" }
    for ($index=0; $index -lt $Expected.Length; $index++) {
        if ($Bytes[$Offset+$index] -ne $Expected[$index]) { throw "$Name 与固定基线不符。" }
    }
}

function Assert-ConfigUInt32 {
    param([byte[]]$Bytes, [int]$Offset, [uint32]$Expected, [string]$Name)
    if ([BitConverter]::ToUInt32($Bytes,$Offset) -ne $Expected) { throw "$Name 与固定布局不符。" }
}

function Set-ConfigUInt32 {
    param([byte[]]$Bytes, [int]$Offset, [uint32]$Value)
    [Array]::Copy([BitConverter]::GetBytes($Value),0,$Bytes,$Offset,4)
}

function Assert-ConfigUnlinkedPath {
    param([string]$Path, [switch]$MayNotExist)
    $current = $Path
    if ($MayNotExist -and -not (Test-Path -LiteralPath $current)) { $current = Split-Path -Parent $current }
    while (-not [string]::IsNullOrEmpty($current)) {
        $item = Get-Item -LiteralPath $current -Force
        $link = $item.PSObject.Properties['LinkType']
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0 -or ($null -ne $link -and -not [string]::IsNullOrEmpty([string]$link.Value))) { throw '暂存路径不能包含目录链接或文件链接。' }
        $parent = [IO.Directory]::GetParent($current)
        if ($null -eq $parent) { break }
        $current = $parent.FullName
    }
}

function Get-ConfigTemporaryPath {
    param([string]$Path, [switch]$MayNotExist)
    $temporary = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd([char[]]'\/')
    $full = [IO.Path]::GetFullPath($Path)
    if ($full.StartsWith('\\',[StringComparison]::Ordinal) -or -not $full.StartsWith($temporary+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) { throw '本构建步骤只允许操作 TEMP 中的暂存文件。' }
    Assert-ConfigUnlinkedPath $full -MayNotExist:$MayNotExist
    return $full
}

function Read-ConfigImageBytes {
    param([IO.FileStream]$Stream)
    if ($Stream.Length -ne $expectedLength) { throw '暂存主程序长度不是固定基线。' }
    $bytes = New-Object byte[] $expectedLength
    $Stream.Position=0
    $offset=0
    while ($offset -lt $bytes.Length) {
        $count=$Stream.Read($bytes,$offset,$bytes.Length-$offset)
        if ($count -eq 0) { throw '读取暂存主程序时意外到达末尾。' }
        $offset+=$count
    }
    return ,$bytes
}

function Write-ConfigImageBytes {
    param([IO.FileStream]$Stream, [byte[]]$Bytes)
    $Stream.Position=0
    $Stream.SetLength($Bytes.Length)
    $Stream.Write($Bytes,0,$Bytes.Length)
    $Stream.Flush($true)
}

$sourceInit = Convert-ConfigHex '4532e4'
$resultInit = Convert-ConfigHex '41b401'
$sourceCall = Convert-ConfigHex '90488d4d97ff153bb7d100'
$resultCall = Convert-ConfigHex 'e8f1bd5c01448ae0909090'
$resultTail = Convert-ConfigHex 'd0797901f5797901f8797901000000004883ec284488e04584ff750232c088442420488d4d97ff1534f974ff8a4424204883c428c30000000104010004420000'
$originalFunction = Convert-ConfigHex 'a0b81c001abe1c0010023501'
$lastFunction = Convert-ConfigHex 'b08070014d81700160817001'

function Assert-ConfigImageLayout {
    param([byte[]]$Bytes, [bool]$Modified)
    if ($Bytes.Length -ne $expectedLength) { throw '主程序文件长度发生变化。' }
    Assert-ConfigBytes $Bytes 0 (Convert-ConfigHex '4d5a') 'DOS 头'
    Assert-ConfigUInt32 $Bytes 0x3C 0x158 'PE 头位置'
    Assert-ConfigBytes $Bytes 0x158 (Convert-ConfigHex '5045000064860800') 'PE 签名、架构及八节声明'
    Assert-ConfigBytes $Bytes 0x16C (Convert-ConfigHex 'f0002200') '可选头长度与映像属性'
    Assert-ConfigBytes $Bytes 0x170 (Convert-ConfigHex '0b02') 'PE32+ 格式'
    if ([BitConverter]::ToUInt64($Bytes,0x188) -ne 0x140000000L) { throw '映像基址发生变化。' }
    Assert-ConfigUInt32 $Bytes 0x190 0x1000 '节对齐'
    Assert-ConfigUInt32 $Bytes 0x194 0x200 '文件对齐'
    Assert-ConfigUInt32 $Bytes 0x1A8 0x1798000 '映像大小'
    Assert-ConfigUInt32 $Bytes 0x1AC 0x400 '头大小'
    Assert-ConfigUInt32 $Bytes 0x1F8 0x17081C4 '异常表 RVA'
    Assert-ConfigBytes $Bytes 0x378 (Convert-ConfigHex '2e747333736b696e') '固定末节名称'
    Assert-ConfigUInt32 $Bytes 0x384 0x1708000 '末节 RVA'
    Assert-ConfigUInt32 $Bytes 0x388 0x8FA00 '末节原始长度'
    Assert-ConfigUInt32 $Bytes 0x38C 0x16EF000 '末节原始偏移'
    Assert-ConfigUInt32 $Bytes 0x39C 0x60000020 '末节执行与读取权限'
    Assert-ConfigBytes $Bytes 0x16FB9C8 $originalFunction '原配置函数展开记录'
    Assert-ConfigBytes $Bytes 0x177E9B4 $lastFunction '原异常表最后一项'
    # 原函数指向这段清理代码末端的三个直接分支全部到 BBE5，不进入被覆盖区间。
    # 被替换的 BBDA..BBE4 只在已匹配目录名称并构造分隔字符串后顺序执行。
    $branches=@(
        [pscustomobject]@{rva=0x1CBA4E;offset=0x1CAE4E;length=5;displacement=1;hex='e992010000'},
        [pscustomobject]@{rva=0x1CBACD;offset=0x1CAECD;length=5;displacement=1;hex='e913010000'},
        [pscustomobject]@{rva=0x1CBB4A;offset=0x1CAF4A;length=6;displacement=2;hex='0f8495000000'}
    )
    foreach ($branch in $branches) {
        Assert-ConfigBytes $Bytes $branch.offset (Convert-ConfigHex $branch.hex) '原配置参数分支'
        $targetRva=[long]$branch.rva+$branch.length+[BitConverter]::ToInt32($Bytes,$branch.offset+$branch.displacement)
        if ($targetRva -ne 0x1CBBE5 -or ($targetRva -ge 0x1CBBDA -and $targetRva -lt 0x1CBBE5)) { throw '原分支目标进入替换区间或偏离固定控制流。' }
    }
    $header=New-Object byte[] 0x400
    [Array]::Copy($Bytes,0,$header,0,$header.Length)
    if ($Modified) {
        Assert-ConfigUInt32 $Bytes 0x380 0x8FA00 '候选末节虚拟长度'
        Assert-ConfigUInt32 $Bytes 0x1FC 0x8F808 '候选异常表长度'
        Assert-ConfigBytes $Bytes 0x1CADA2 $resultInit '候选默认根指令'
        Assert-ConfigBytes $Bytes 0x1CAFDA $resultCall '候选析构调用点'
        Assert-ConfigBytes $Bytes $tailOffset $resultTail '候选尾部代码与展开信息'
        if ((Get-ConfigImageHash $header) -cne $resultHeaderHash) { throw '候选 PE 头摘要不匹配。' }
    } else {
        Assert-ConfigUInt32 $Bytes 0x380 0x8F9C0 '原末节虚拟长度'
        Assert-ConfigUInt32 $Bytes 0x1FC 0x8F7FC '原异常表长度'
        Assert-ConfigBytes $Bytes 0x1CADA2 $sourceInit '原默认根指令'
        Assert-ConfigBytes $Bytes 0x1CAFDA $sourceCall '原析构调用点'
        Assert-ConfigBytes $Bytes $tailOffset (New-Object byte[] 64) '原末尾六十四字节零填充'
        if ((Get-ConfigImageHash $header) -cne $sourceHeaderHash) { throw '原 PE 头摘要不匹配。' }
    }
    if ([BitConverter]::ToUInt32($Bytes,0x1B0) -ne [TeamSpeakUserConfigDefaultImage]::Checksum($Bytes)) { throw 'PE 校验和不匹配。' }
}

try {
    $target = Get-ConfigTemporaryPath $TargetPath
    if ([IO.Path]::GetFileName($target) -cne 'ts3client_win64.exe' -or (Get-Item -LiteralPath $target -Force).PSIsContainer) { throw '目标必须是 TEMP 中的 ts3client_win64.exe 暂存文件。' }
    if ([string]::IsNullOrWhiteSpace($ReportPath)) { $ReportPath=Join-Path ([IO.Path]::GetTempPath()) ('ts3-v10-user-config-default-'+[Guid]::NewGuid().ToString('N')+'.json') }
    $report = Get-ConfigTemporaryPath $ReportPath -MayNotExist
    if ([string]::Equals($target,$report,[StringComparison]::OrdinalIgnoreCase)) { throw '审计路径不能与主程序路径相同。' }
    if (-not (Test-Path -LiteralPath (Split-Path -Parent $report) -PathType Container)) { throw 'TEMP 审计目录必须已存在。' }
    $stream=[IO.File]::Open($target,[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    try {
        [TeamSpeakUserConfigDefaultImage]::RequireSingleLink($stream.SafeFileHandle)
        [byte[]]$original=Read-ConfigImageBytes $stream
        $beforeHash=Get-ConfigImageHash $original
        $idempotent=$beforeHash -ceq $resultHash
        if ($beforeHash -cne $sourceHash -and -not $idempotent) { throw '主程序既不是已核对的原基线，也不是本步骤的固定结果，拒绝修改。' }
        Assert-ConfigImageLayout $original $idempotent
        $ranges=@(
            [pscustomobject]@{name='PE 校验和';offset=0x1B0;length=4},
            [pscustomobject]@{name='异常表长度';offset=0x1FC;length=4},
            [pscustomobject]@{name='末节虚拟长度';offset=0x380;length=4},
            [pscustomobject]@{name='默认配置根标志';offset=0x1CADA2;length=3},
            [pscustomobject]@{name='原析构调用点';offset=0x1CAFDA;length=11},
            [pscustomobject]@{name='尾部函数表、调用代码及展开信息';offset=$tailOffset;length=64}
        )
        if (-not $idempotent) {
            [byte[]]$candidate=$original.Clone()
            [Array]::Copy($resultInit,0,$candidate,0x1CADA2,$resultInit.Length)
            [Array]::Copy($resultCall,0,$candidate,0x1CAFDA,$resultCall.Length)
            [Array]::Copy($resultTail,0,$candidate,$tailOffset,$resultTail.Length)
            Set-ConfigUInt32 $candidate 0x1FC 0x8F808
            Set-ConfigUInt32 $candidate 0x380 0x8FA00
            Set-ConfigUInt32 $candidate 0x1B0 ([TeamSpeakUserConfigDefaultImage]::Checksum($candidate))
            [TeamSpeakUserConfigDefaultImage]::RequireOnlyChanges($original,$candidate,[int[]]@($ranges|ForEach-Object {$_.offset}),[int[]]@($ranges|ForEach-Object {$_.length}))
            Assert-ConfigImageLayout $candidate $true
            if ((Get-ConfigImageHash $candidate) -cne $resultHash) { throw '生成的候选不符合固定结果摘要，尚未写入。' }
            try {
                Write-ConfigImageBytes $stream $candidate
                if ((Get-ConfigImageHash (Read-ConfigImageBytes $stream)) -cne $resultHash) { throw '写入后读回摘要不匹配。' }
            } catch {
                $failure=$_.Exception.Message
                try {
                    Write-ConfigImageBytes $stream $original
                    if ((Get-ConfigImageHash (Read-ConfigImageBytes $stream)) -cne $sourceHash) { throw '还原原暂存文件后摘要不匹配。' }
                } catch { throw "暂存写入失败且回滚失败。写入错误：$failure；回滚错误：$($_.Exception.Message)" }
                throw "暂存写入失败，已恢复原字节：$failure"
            }
            $final=$candidate
        } else { $final=$original }
        $audit=[ordered]@{
            kind='teamspeak-user-config-default-audit-v1'
            description='仅调整缺省配置根；原环境、注册表、参数匹配及版本逻辑保留。仅处理 TEMP 暂存。'
            target=$target;inputSha256=$beforeHash;sha256=$resultHash;length=$expectedLength;idempotent=$idempotent
            sectionCount=8;imageSize=0x1798000;runtimeFunctionRva=$tailRva
            stub=[ordered]@{begin=0x17979D0;end=0x17979F5;length=37;unwind=0x17979F8;unwindHex='0104010004420000'}
            preservedBranches=@(
                [ordered]@{rva=0x1CBA4E;target=0x1CBBE5},
                [ordered]@{rva=0x1CBACD;target=0x1CBBE5},
                [ordered]@{rva=0x1CBB4A;target=0x1CBBE5}
            )
            boundaries=@($ranges|ForEach-Object {[ordered]@{name=$_.name;fileOffset=$_.offset;length=$_.length;bytes=(Get-ConfigHex $final $_.offset $_.length)}})
        }
    } finally { $stream.Dispose() }
    $reportStream=[IO.File]::Open($report,[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    try {
        [TeamSpeakUserConfigDefaultImage]::RequireSingleLink($reportStream.SafeFileHandle)
        if ($reportStream.Length -gt 1048576) { throw '已有审计文件长度异常，拒绝覆盖。' }
        if ($reportStream.Length -gt 0) {
            $reader=New-Object IO.StreamReader($reportStream,[Text.Encoding]::UTF8,$true,1024,$true)
            try {$oldReport=$reader.ReadToEnd()|ConvertFrom-Json} finally {$reader.Dispose()}
            if ($oldReport.kind -cne 'teamspeak-user-config-default-audit-v1') { throw '已有文件不是本步骤的审计文件，拒绝覆盖。' }
        }
        $bytes=[Text.UTF8Encoding]::new($false).GetBytes(($audit|ConvertTo-Json -Depth 8))
        Write-ConfigImageBytes $reportStream $bytes
    } finally { $reportStream.Dispose() }
    if ($idempotent) { Write-Output "暂存文件已是固定结果，未重复写入；SHA256：$resultHash。审计：$report" }
    else { Write-Output "本机配置默认根构建完成；仅六处审计范围，文件长度、节数量和映像大小不变。SHA256：$resultHash。审计：$report" }
} catch {
    Write-Error ('构建失败：'+$_.Exception.Message) -ErrorAction Continue
    exit 1
}
