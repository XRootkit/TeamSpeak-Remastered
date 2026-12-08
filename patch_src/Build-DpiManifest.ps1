[CmdletBinding()]
param(
    [string]$MtPath,
    [string]$TargetPath,
    [string]$ReportPath
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false)
$baselineHash = '367a6530be03e8526ad6ebb8743b4ff07944ba1a29ad8f709cedae398aacf1df'
$resultHash = '32df4e23877e33e43e2ace0b206e16714e2b93b6dae60e0ece2d84a6b6abe256'
$mtHash = 'f3f5e7f741a02b9888c40264ce17e7ce6e13fc30f0bd59569bb37589d8bd4fdd'
$dependencyHash = 'b90356536ec83b502b922090fad5984db06d1f180c66b82d050bb52032716f8b'
$packageRoot = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$packageExecutable = Join-Path $packageRoot 'teamspeak\ts3client_win64.exe'
if (-not $TargetPath) { $TargetPath = $packageExecutable }
$targetPath = [IO.Path]::GetFullPath($TargetPath)
$manifestPath = Join-Path $PSScriptRoot 'DpiManifest.manifest'
if (-not $ReportPath) { $ReportPath = Join-Path ([IO.Path]::GetTempPath()) ('ts3-v8-dpi-audit-' + [Guid]::NewGuid().ToString('N') + '.json') }
$reportPath = [IO.Path]::GetFullPath($ReportPath)

# 只允许写本包主程序或临时构建产物；不能把目标指向原版或旧版目录。
$temporaryRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
if (-not [string]::Equals($targetPath, $packageExecutable, [StringComparison]::OrdinalIgnoreCase) -and
    -not $targetPath.StartsWith($temporaryRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw '清单目标只能是本包主程序或临时构建目录内的主程序。'
}
if (-not $reportPath.StartsWith($temporaryRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw '审计报告只能写入系统临时构建目录。'
}
if (-not (Test-Path -LiteralPath $targetPath -PathType Leaf)) { throw '本包缺少 teamspeak\ts3client_win64.exe。' }
if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) { throw '缺少清单源文件 DpiManifest.manifest。' }
foreach ($process in @(Get-Process -Name 'ts3client_win64' -ErrorAction SilentlyContinue)) {
    if (-not $process.Path -or [string]::Equals($process.Path, $targetPath, [StringComparison]::OrdinalIgnoreCase)) {
        throw '请先完全退出本包客户端，再构建内嵌清单。'
    }
}
$currentHash = (Get-FileHash -LiteralPath $targetPath -Algorithm SHA256).Hash.ToLowerInvariant()
if ($currentHash -ceq $resultHash) {
    Write-Output '本包主程序已包含经过固定摘要核验的 PerMonitorV2 内嵌清单，无需重复写入。'
    return
}
if ($currentHash -cne $baselineHash) { throw ('只接受固定 v7 主程序；当前摘要：' + $currentHash) }

if (-not $MtPath) {
    $temporaryTool = Join-Path $env:TEMP 'codex-ts3-v7-native-tools-20261030\windows-sdk\bin\10.0.19041.0\x64\mt.exe'
    $candidates = @($temporaryTool)
    if (${env:ProgramFiles(x86)}) { $candidates += Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin\10.0.19041.0\x64\mt.exe' }
    if ($env:WindowsSdkDir) { $candidates += Join-Path $env:WindowsSdkDir 'bin\10.0.19041.0\x64\mt.exe' }
    $MtPath = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (-not $MtPath -or -not (Test-Path -LiteralPath $MtPath -PathType Leaf)) {
    throw '未找到 Windows SDK 10.0.19041.0 x64 的 mt.exe。请通过 -MtPath 指定；同目录必须包含官方 midlrtmd.dll。'
}
$MtPath = (Resolve-Path -LiteralPath $MtPath).Path
$dependencyPath = Join-Path (Split-Path -Parent $MtPath) 'midlrtmd.dll'
foreach ($tool in @(@{Path=$MtPath; Hash=$mtHash}, @{Path=$dependencyPath; Hash=$dependencyHash})) {
    if (-not (Test-Path -LiteralPath $tool.Path -PathType Leaf)) { throw ('官方工具缺少文件：' + $tool.Path) }
    if ((Get-FileHash -LiteralPath $tool.Path -Algorithm SHA256).Hash.ToLowerInvariant() -cne $tool.Hash) {
        throw ('官方 SDK 工具摘要不匹配：' + $tool.Path)
    }
    $signature = Get-AuthenticodeSignature -LiteralPath $tool.Path
    if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'CN=Microsoft Corporation,') {
        throw ('官方 SDK 工具的微软签名验证失败：' + $tool.Path)
    }
}

if (-not ('Ts3DpiV8.Audit' -as [type])) {
    Add-Type -ReferencedAssemblies @('System.dll', 'System.Core.dll', 'System.Xml.dll', 'System.Security.dll') -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Xml;

namespace Ts3DpiV8 {
    public sealed class Section {
        public string Name;
        public uint RelativeVirtualAddress, VirtualSize, SizeOfRawData, PointerToRawData, Characteristics;
        public string VirtualAddress, Sha256;
        internal int HeaderOffset;
    }
    public sealed class Resource {
        public string Key, Sha256;
        public uint Size, CodePage, Reserved;
        internal byte[] Bytes;
        internal int DataEntryOffset;
    }
    public sealed class HeaderChange {
        public string Field;
        public int Offset, Length;
        public string Before, After;
    }
    public sealed class Report {
        public string BaselineSha256, ResultSha256, ImageBase;
        public long BaselineLength, ResultLength;
        public uint EntryPoint;
        public bool NonResourceSectionsUnchanged, OtherResourcesUnchanged, AsInvokerPreserved, PerMonitorV2Embedded;
        public bool CertificateDirectoryCleared, UnmappedBytesChecked, PeChecksumValid;
        public int PreservedResourceCount;
        public string ModifiedResource, CertificateNote;
        public Section[] BaselineSections, ResultSections;
        public Resource[] ResultResources;
        public HeaderChange[] ChangedHeaderFields;
    }
    internal sealed class Image {
        internal byte[] Bytes;
        internal int OptionalOffset, HeadersSize;
        internal ulong ImageBase;
        internal uint EntryPoint, CertificateOffset, CertificateSize;
        internal List<Section> Sections = new List<Section>();
        internal Dictionary<string, Resource> Resources = new Dictionary<string, Resource>(StringComparer.Ordinal);
        internal uint U32(int offset) { Check(offset, 4); return BitConverter.ToUInt32(Bytes, offset); }
        internal ushort U16(int offset) { Check(offset, 2); return BitConverter.ToUInt16(Bytes, offset); }
        internal void Check(int offset, int count) {
            if (offset < 0 || count < 0 || (long)offset + count > Bytes.Length) throw new InvalidDataException("PE 文件范围无效。");
        }
        internal Image(byte[] bytes) {
            Bytes = bytes;
            Check(0, 64);
            if (U16(0) != 0x5a4d) throw new InvalidDataException("文件不是有效的 PE 主程序。");
            int pe = checked((int)U32(0x3c));
            if (U32(pe) != 0x4550 || U16(pe + 4) != 0x8664) throw new InvalidDataException("只支持 x64 PE 主程序。");
            OptionalOffset = pe + 24;
            if (U16(OptionalOffset) != 0x20b || U32(OptionalOffset + 108) != 16) throw new InvalidDataException("PE 可选头不符合固定基线。");
            Check(OptionalOffset, 240);
            ImageBase = BitConverter.ToUInt64(Bytes, OptionalOffset + 24);
            EntryPoint = U32(OptionalOffset + 16);
            HeadersSize = checked((int)U32(OptionalOffset + 60));
            CertificateOffset = U32(OptionalOffset + 144);
            CertificateSize = U32(OptionalOffset + 148);
            int table = OptionalOffset + U16(pe + 20), count = U16(pe + 6);
            Check(0, HeadersSize);
            for (int i = 0; i < count; i++) {
                int h = table + i * 40;
                Check(h, 40);
                Section section = new Section();
                section.HeaderOffset = h;
                section.Name = Encoding.ASCII.GetString(Bytes, h, 8).TrimEnd('\0');
                section.VirtualSize = U32(h + 8);
                section.RelativeVirtualAddress = U32(h + 12);
                section.SizeOfRawData = U32(h + 16);
                section.PointerToRawData = U32(h + 20);
                section.Characteristics = U32(h + 36);
                section.VirtualAddress = "0x" + (ImageBase + section.RelativeVirtualAddress).ToString("x");
                Check(checked((int)section.PointerToRawData), checked((int)section.SizeOfRawData));
                section.Sha256 = Audit.Hash(Bytes, checked((int)section.PointerToRawData), checked((int)section.SizeOfRawData));
                Sections.Add(section);
            }
            uint resourceRva = U32(OptionalOffset + 128);
            if (resourceRva == 0) throw new InvalidDataException("主程序没有内嵌资源。");
            int root = FileOffset(resourceRva);
            WalkResources(root, root, "", 0);
        }
        internal int FileOffset(uint rva) {
            foreach (Section section in Sections) {
                if (rva >= section.RelativeVirtualAddress && (ulong)rva < (ulong)section.RelativeVirtualAddress + section.SizeOfRawData)
                    return checked((int)(section.PointerToRawData + rva - section.RelativeVirtualAddress));
            }
            throw new InvalidDataException("资源 RVA 不对应有效文件范围。");
        }
        private void WalkResources(int root, int directory, string prefix, int depth) {
            if (depth > 3) throw new InvalidDataException("资源目录层数异常。");
            int count = U16(directory + 12) + U16(directory + 14);
            Check(directory + 16, checked(count * 8));
            for (int i = 0; i < count; i++) {
                int entry = directory + 16 + 8 * i;
                uint name = U32(entry), value = U32(entry + 4);
                string component;
                if ((name & 0x80000000) != 0) {
                    int position = checked(root + (int)(name & 0x7fffffff)), length = U16(position);
                    Check(position + 2, length * 2);
                    component = "名称:" + Encoding.Unicode.GetString(Bytes, position + 2, length * 2);
                } else component = name.ToString();
                string key = prefix.Length == 0 ? component : prefix + "/" + component;
                if ((value & 0x80000000) != 0) {
                    WalkResources(root, checked(root + (int)(value & 0x7fffffff)), key, depth + 1);
                } else {
                    int dataEntry = checked(root + (int)value);
                    uint size = U32(dataEntry + 4);
                    int offset = FileOffset(U32(dataEntry));
                    Check(offset, checked((int)size));
                    Resource resource = new Resource();
                    resource.Key = key; resource.Size = size; resource.CodePage = U32(dataEntry + 8);
                    resource.Reserved = U32(dataEntry + 12); resource.DataEntryOffset = dataEntry;
                    resource.Bytes = new byte[checked((int)size)];
                    Buffer.BlockCopy(Bytes, offset, resource.Bytes, 0, resource.Bytes.Length);
                    resource.Sha256 = Audit.Hash(resource.Bytes, 0, resource.Bytes.Length);
                    Resources.Add(key, resource);
                }
            }
        }
    }
    public static class Audit {
        [StructLayout(LayoutKind.Sequential)]
        private struct FileInformation {
            public uint Attributes;
            public System.Runtime.InteropServices.ComTypes.FILETIME CreationTime, LastAccessTime, LastWriteTime;
            public uint VolumeSerialNumber, FileSizeHigh, FileSizeLow, NumberOfLinks, FileIndexHigh, FileIndexLow;
        }
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool GetFileInformationByHandle(IntPtr handle, out FileInformation information);
        [DllImport("imagehlp.dll", SetLastError = true)]
        private static extern IntPtr CheckSumMappedFile(IntPtr baseAddress, uint fileLength, out uint headerSum, out uint checksum);

        public static void AssertSingleLink(FileStream stream) {
            FileInformation information;
            if (!GetFileInformationByHandle(stream.SafeFileHandle.DangerousGetHandle(), out information))
                throw new IOException("无法读取主程序文件身份信息。");
            if (information.NumberOfLinks != 1 || (information.Attributes & 0x400) != 0)
                throw new IOException("主程序存在硬链接或重解析点，拒绝原地修改。");
        }
        public static string Hash(byte[] bytes, int offset, int count) {
            using (SHA256 algorithm = SHA256.Create()) return BitConverter.ToString(algorithm.ComputeHash(bytes, offset, count)).Replace("-", "").ToLowerInvariant();
        }
        public static string StreamHash(Stream stream) {
            stream.Position = 0;
            using (SHA256 algorithm = SHA256.Create()) return BitConverter.ToString(algorithm.ComputeHash(stream)).Replace("-", "").ToLowerInvariant();
        }
        public static void FinalizeResourceMetadataAndChecksum(byte[] baseline, string path) {
            byte[] bytes = File.ReadAllBytes(path);
            Image original = new Image(baseline), image = new Image(bytes);
            if (original.Resources.Count != image.Resources.Count) throw new InvalidDataException("mt.exe 改变了资源条目数量。");
            // mt.exe 会把所有资源代码页改成系统代码页；逐项恢复原代码页和保留字段。
            foreach (KeyValuePair<string, Resource> item in original.Resources) {
                Resource resource;
                if (!image.Resources.TryGetValue(item.Key, out resource)) throw new InvalidDataException("mt.exe 丢失了原资源条目。");
                Buffer.BlockCopy(BitConverter.GetBytes(item.Value.CodePage), 0, bytes, resource.DataEntryOffset + 8, 4);
                Buffer.BlockCopy(BitConverter.GetBytes(item.Value.Reserved), 0, bytes, resource.DataEntryOffset + 12, 4);
            }
            // mt.exe 会移除旧证书字节，却留下证书目录；必须清空失效指针并重算校验和。
            Array.Clear(bytes, image.OptionalOffset + 144, 8);
            Array.Clear(bytes, image.OptionalOffset + 64, 4);
            GCHandle handle = GCHandle.Alloc(bytes, GCHandleType.Pinned);
            try {
                uint oldChecksum, newChecksum;
                if (CheckSumMappedFile(handle.AddrOfPinnedObject(), checked((uint)bytes.Length), out oldChecksum, out newChecksum) == IntPtr.Zero)
                    throw new InvalidOperationException("Windows 无法计算 PE 校验和。");
                Buffer.BlockCopy(BitConverter.GetBytes(newChecksum), 0, bytes, image.OptionalOffset + 64, 4);
            } finally { handle.Free(); }
            File.WriteAllBytes(path, bytes);
        }
        private static XmlDocument Manifest(Resource resource) {
            XmlReaderSettings settings = new XmlReaderSettings();
            settings.DtdProcessing = DtdProcessing.Prohibit; settings.XmlResolver = null;
            XmlDocument document = new XmlDocument(); document.XmlResolver = null;
            using (MemoryStream stream = new MemoryStream(resource.Bytes))
            using (XmlReader reader = XmlReader.Create(stream, settings)) document.Load(reader);
            return document;
        }
        private static void ValidateManifest(Resource resource, bool dpi) {
            XmlDocument document = Manifest(resource);
            XmlNamespaceManager ns = new XmlNamespaceManager(document.NameTable);
            ns.AddNamespace("v1", "urn:schemas-microsoft-com:asm.v1");
            ns.AddNamespace("v3", "urn:schemas-microsoft-com:asm.v3");
            ns.AddNamespace("dpi2005", "http://schemas.microsoft.com/SMI/2005/WindowsSettings");
            ns.AddNamespace("dpi2016", "http://schemas.microsoft.com/SMI/2016/WindowsSettings");
            XmlNode permission = document.SelectSingleNode("/v1:assembly/v3:trustInfo/v3:security/v3:requestedPrivileges/v3:requestedExecutionLevel", ns);
            if (permission == null || permission.Attributes["level"].Value != "asInvoker" || permission.Attributes["uiAccess"].Value != "false")
                throw new InvalidDataException("内嵌清单没有保留 asInvoker 与 uiAccess=false。");
            if (dpi) {
                XmlNode awareness = document.SelectSingleNode("/v1:assembly/v3:application/v3:windowsSettings/dpi2016:dpiAwareness", ns);
                XmlNode legacy = document.SelectSingleNode("/v1:assembly/v3:application/v3:windowsSettings/dpi2005:dpiAware", ns);
                if (awareness == null || awareness.InnerText != "PerMonitorV2" || legacy == null || legacy.InnerText != "true/pm")
                    throw new InvalidDataException("内嵌清单没有正确启用 PerMonitorV2 与旧版回退。");
                if (document.SelectNodes("//*", ns).Count != 9) throw new InvalidDataException("清单包含未经批准的额外元素。");
            }
        }
        private static void Allow(List<HeaderChange> fields, string name, int offset, int length) {
            HeaderChange change = new HeaderChange(); change.Field = name; change.Offset = offset; change.Length = length; fields.Add(change);
        }
        private static void CheckUnmappedBytes(Image image, bool allowCertificate) {
            List<Section> ordered = new List<Section>(image.Sections);
            ordered.Sort(delegate(Section first, Section second) { return first.PointerToRawData.CompareTo(second.PointerToRawData); });
            int position = image.HeadersSize;
            foreach (Section section in ordered) {
                int start = checked((int)section.PointerToRawData);
                if (start < position) throw new InvalidDataException("PE 节的文件范围发生重叠。");
                CheckPadding(image, position, start, allowCertificate);
                position = checked(start + (int)section.SizeOfRawData);
            }
            CheckPadding(image, position, image.Bytes.Length, allowCertificate);
        }
        private static void CheckPadding(Image image, int start, int end, bool allowCertificate) {
            for (int i = start; i < end; i++) {
                if (allowCertificate && (ulong)i >= image.CertificateOffset && (ulong)i < (ulong)image.CertificateOffset + image.CertificateSize) continue;
                if (image.Bytes[i] != 0) throw new InvalidDataException("节以外包含未经批准的非零数据。");
            }
        }
        public static Report Compare(byte[] beforeBytes, byte[] afterBytes) {
            Image before = new Image(beforeBytes), after = new Image(afterBytes);
            if (before.OptionalOffset != after.OptionalOffset || before.HeadersSize != after.HeadersSize || before.Sections.Count != after.Sections.Count)
                throw new InvalidDataException("PE 结构发生未经批准的变动。");
            List<HeaderChange> fields = new List<HeaderChange>();
            Allow(fields, "SizeOfInitializedData", before.OptionalOffset + 8, 4);
            Allow(fields, "SizeOfImage", before.OptionalOffset + 56, 4);
            Allow(fields, "CheckSum", before.OptionalOffset + 64, 4);
            Allow(fields, "ResourceDirectory.Size", before.OptionalOffset + 132, 4);
            Allow(fields, "SecurityDirectory", before.OptionalOffset + 144, 8);
            for (int i = 0; i < before.Sections.Count; i++) {
                Section first = before.Sections[i], second = after.Sections[i];
                if (first.Name != second.Name || first.RelativeVirtualAddress != second.RelativeVirtualAddress || first.VirtualAddress != second.VirtualAddress || first.Characteristics != second.Characteristics)
                    throw new InvalidDataException("PE 节名称、RVA、虚拟地址或权限发生变化：" + first.Name);
                Allow(fields, first.Name + ".PointerToRawData", first.HeaderOffset + 20, 4);
                if (first.Name == ".rsrc") {
                    Allow(fields, ".rsrc.VirtualSize", first.HeaderOffset + 8, 4);
                    Allow(fields, ".rsrc.SizeOfRawData", first.HeaderOffset + 16, 4);
                } else if (first.VirtualSize != second.VirtualSize || first.SizeOfRawData != second.SizeOfRawData || first.Sha256 != second.Sha256) {
                    throw new InvalidDataException("非资源节字节或大小发生变化：" + first.Name);
                }
            }
            bool[] allowed = new bool[before.HeadersSize];
            List<HeaderChange> changed = new List<HeaderChange>();
            foreach (HeaderChange field in fields) {
                bool differs = false;
                for (int i = field.Offset; i < field.Offset + field.Length; i++) { allowed[i] = true; differs |= before.Bytes[i] != after.Bytes[i]; }
                if (differs) {
                    field.Before = BitConverter.ToString(before.Bytes, field.Offset, field.Length).Replace("-", "").ToLowerInvariant();
                    field.After = BitConverter.ToString(after.Bytes, field.Offset, field.Length).Replace("-", "").ToLowerInvariant();
                    changed.Add(field);
                }
            }
            for (int i = 0; i < before.HeadersSize; i++) {
                if (!allowed[i] && before.Bytes[i] != after.Bytes[i]) throw new InvalidDataException("未获准的 PE 头变化，文件偏移：" + i);
            }
            if (before.Resources.Count != after.Resources.Count) throw new InvalidDataException("内嵌资源条目数量发生变化。");
            const string manifestKey = "24/1/1033";
            int preserved = 0;
            foreach (KeyValuePair<string, Resource> item in before.Resources) {
                Resource resource;
                if (!after.Resources.TryGetValue(item.Key, out resource)) throw new InvalidDataException("内嵌资源丢失：" + item.Key);
                if (item.Key == manifestKey) continue;
                if (resource.Sha256 != item.Value.Sha256 || resource.Size != item.Value.Size || resource.CodePage != item.Value.CodePage || resource.Reserved != item.Value.Reserved)
                    throw new InvalidDataException("非清单资源发生变化：" + item.Key);
                preserved++;
            }
            if (!before.Resources.ContainsKey(manifestKey) || !after.Resources.ContainsKey(manifestKey)) throw new InvalidDataException("没有找到唯一的原语言清单资源。");
            ValidateManifest(before.Resources[manifestKey], false);
            ValidateManifest(after.Resources[manifestKey], true);
            if (after.CertificateOffset != 0 || after.CertificateSize != 0) throw new InvalidDataException("失效的证书目录未清空。");
            CheckUnmappedBytes(before, true); CheckUnmappedBytes(after, false);
            GCHandle handle = GCHandle.Alloc(afterBytes, GCHandleType.Pinned);
            try {
                uint storedChecksum, calculatedChecksum;
                if (CheckSumMappedFile(handle.AddrOfPinnedObject(), checked((uint)afterBytes.Length), out storedChecksum, out calculatedChecksum) == IntPtr.Zero || storedChecksum != calculatedChecksum)
                    throw new InvalidDataException("嵌入后的 PE 校验和不匹配。");
            } finally { handle.Free(); }
            Report result = new Report();
            result.BaselineSha256 = Hash(beforeBytes, 0, beforeBytes.Length); result.ResultSha256 = Hash(afterBytes, 0, afterBytes.Length);
            result.BaselineLength = beforeBytes.Length; result.ResultLength = afterBytes.Length;
            result.ImageBase = "0x" + after.ImageBase.ToString("x"); result.EntryPoint = after.EntryPoint;
            result.NonResourceSectionsUnchanged = true; result.OtherResourcesUnchanged = true;
            result.AsInvokerPreserved = true; result.PerMonitorV2Embedded = true;
            result.CertificateDirectoryCleared = true; result.UnmappedBytesChecked = true; result.PeChecksumValid = true;
            result.ModifiedResource = manifestKey; result.PreservedResourceCount = preserved;
            result.CertificateNote = "旧数字签名无法覆盖修改后的资源；移除旧证书及其对齐空隙，清空证书目录并重新计算 PE 校验和。";
            result.BaselineSections = before.Sections.ToArray(); result.ResultSections = after.Sections.ToArray();
            result.ResultResources = new List<Resource>(after.Resources.Values).ToArray(); result.ChangedHeaderFields = changed.ToArray();
            return result;
        }
    }
}
'@
}

[byte[]]$originalBytes = [IO.File]::ReadAllBytes($targetPath)
if ([Ts3DpiV8.Audit]::Hash($originalBytes, 0, $originalBytes.Length) -cne $baselineHash) { throw '主程序在构建前发生变化。' }
$stageRoot = Join-Path $env:TEMP ('ts3-v8-dpi-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $stageRoot | Out-Null
$stageExecutable = Join-Path $stageRoot 'ts3client_win64.exe'
[IO.File]::WriteAllBytes($stageExecutable, $originalBytes)
& $MtPath -nologo -manifest $manifestPath ('-outputresource:' + $stageExecutable + ';#1')
if ($LASTEXITCODE -ne 0) { throw ('mt.exe 清单嵌入失败，退出码：' + $LASTEXITCODE) }
[Ts3DpiV8.Audit]::FinalizeResourceMetadataAndChecksum($originalBytes, $stageExecutable)
[byte[]]$resultBytes = [IO.File]::ReadAllBytes($stageExecutable)
$audit = [Ts3DpiV8.Audit]::Compare($originalBytes, $resultBytes)
if ($audit.ResultSha256 -cne $resultHash) { throw ('嵌入结果不符合固定摘要：' + $audit.ResultSha256) }
$report = [ordered]@{
    SchemaVersion = 1
    Description = '只修改主程序内嵌 DPI 清单与必要 PE 元数据；全部非资源节、其他资源与原权限保持不变。'
    Tool = [ordered]@{
        Name = 'Windows SDK mt.exe'
        Version = (Get-Item -LiteralPath $MtPath).VersionInfo.FileVersion
        Sha256 = $mtHash
        Dependency = 'midlrtmd.dll'
        DependencySha256 = $dependencyHash
        OfficialPackage = 'https://api.nuget.org/v3-flatcontainer/microsoft.windows.sdk.cpp/10.0.19041.5/microsoft.windows.sdk.cpp.10.0.19041.5.nupkg'
        PackageEntries = @('c/bin/10.0.19041.0/x64/mt.exe', 'c/bin/10.0.19041.0/x64/midlrtmd.dll', 'c/bin/10.0.19041.0/x64/mt.exe.config')
    }
    ManifestSourceSha256 = (Get-FileHash -LiteralPath $manifestPath -Algorithm SHA256).Hash.ToLowerInvariant()
    Audit = $audit
}
$reportText = ($report | ConvertTo-Json -Depth 12) + [Environment]::NewLine
[IO.File]::WriteAllText((Join-Path $stageRoot 'dpi-manifest-audit.json'), $reportText, (New-Object Text.UTF8Encoding($false)))

# 只有所有字节与结构审计都通过，才在排他文件锁内写回本包主程序；失败立即恢复。
$targetStream = [IO.File]::Open($targetPath, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
try {
    [Ts3DpiV8.Audit]::AssertSingleLink($targetStream)
    if ([Ts3DpiV8.Audit]::StreamHash($targetStream) -cne $baselineHash) { throw '主程序在部署前发生变化。' }
    try {
        $targetStream.Position = 0
        $targetStream.Write($resultBytes, 0, $resultBytes.Length)
        $targetStream.SetLength($resultBytes.Length)
        $targetStream.Flush($true)
        if ([Ts3DpiV8.Audit]::StreamHash($targetStream) -cne $audit.ResultSha256) { throw '主程序写入后的摘要不匹配。' }
        [IO.File]::WriteAllText($reportPath, $reportText, (New-Object Text.UTF8Encoding($false)))
    } catch {
        $failure = $_.Exception.Message
        $targetStream.Position = 0
        $targetStream.Write($originalBytes, 0, $originalBytes.Length)
        $targetStream.SetLength($originalBytes.Length)
        $targetStream.Flush($true)
        if ([Ts3DpiV8.Audit]::StreamHash($targetStream) -cne $baselineHash) { throw '内嵌清单部署与原程序回滚均未通过摘要核验。' }
        throw ('内嵌清单未部署，原主程序已恢复。原因：' + $failure)
    }
} finally { $targetStream.Dispose() }
Write-Output ('已嵌入 PerMonitorV2 清单，保留 asInvoker；主程序 SHA256：' + $audit.ResultSha256)
Write-Output ('全部非资源节和其他 ' + $audit.PreservedResourceCount + ' 项内嵌资源审计通过；报告：' + $reportPath)
Write-Output ('构建中间文件保存在临时目录：' + $stageRoot)
