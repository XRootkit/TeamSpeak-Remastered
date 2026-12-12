#requires -Version 5.1
<#
.SYNOPSIS
在用户自己的 Windows 桌面截取本版客户端所在的真实任务栏。
.DESCRIPTION
请先手动运行本版客户端并切换到希望验证的状态，再运行此脚本。
脚本只读取当前桌面任务栏，不切换桌面、不提权、不启动客户端，也不改变客户端状态。
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$capture = $null
$temporaryFile = $null
$savedFile = $null

try {
    if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
        throw '此脚本只支持 Windows。'
    }

    $versionRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
    $clientPath = [IO.Path]::GetFullPath((Join-Path $versionRoot 'teamspeak_3.7.11\ts3client_win64.exe'))
    if (-not (Test-Path -LiteralPath $clientPath -PathType Leaf)) {
        throw '未找到本版客户端。请保留脚本与版本目录的原有位置。'
    }

    Add-Type -AssemblyName System.Drawing
    if (-not ('TeamSpeakTaskbarCaptureNativeV30' -as [type])) {
        Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public sealed class TeamSpeakTaskbarCaptureResultV30 : IDisposable
{
    public Bitmap Image;
    public int Left, Top, Width, Height, ColorCount;
    public long DetailPixels;
    public void Dispose() { if (Image != null) { Image.Dispose(); Image = null; } }
}

public static class TeamSpeakTaskbarCaptureNativeV30
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern IntPtr FindWindow(string className, string windowName);
    [DllImport("user32.dll", SetLastError = true)]
    public static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool GetWindowRect(IntPtr window, out Rect rectangle);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern IntPtr GetWindowDC(IntPtr window);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern int ReleaseDC(IntPtr window, IntPtr dc);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("gdi32.dll", SetLastError = true)]
    private static extern bool BitBlt(IntPtr destination, int x, int y, int width, int height,
                                     IntPtr source, int sourceX, int sourceY, uint operation);
    [DllImport("kernel32.dll")]
    private static extern void SetLastError(uint error);

    private static Exception Failure(string operation)
    {
        return new InvalidOperationException(operation + "失败，Win32 错误码：" + Marshal.GetLastWin32Error() + "。未生成截图。");
    }

    public static TeamSpeakTaskbarCaptureResultV30 Capture(IntPtr window)
    {
        IntPtr previousDpi;
        try {
            // 只临时设置本脚本线程的像素坐标规则，结束时恢复；不修改任何窗口或系统缩放。
            SetLastError(0);
            previousDpi = SetThreadDpiAwarenessContext(new IntPtr(-4));
        } catch (EntryPointNotFoundException) {
            throw new InvalidOperationException("当前 Windows 不支持准确的物理像素捕获。未生成截图。");
        }
        if (previousDpi == IntPtr.Zero) throw Failure("初始化本脚本的像素坐标");
        try {
            if (!IsWindowVisible(window)) throw new InvalidOperationException("任务栏当前不可见，请先手动展开任务栏。未生成截图。");
            Rect rectangle;
            SetLastError(0);
            if (!GetWindowRect(window, out rectangle)) throw Failure("读取当前桌面任务栏矩形");
            long width = (long)rectangle.Right - rectangle.Left;
            long height = (long)rectangle.Bottom - rectangle.Top;
            if (width < 16 || height < 16 || width > 32768 || height > 32768 || width * height > 100000000)
                throw new InvalidOperationException("任务栏矩形无效或尚未展开。未生成截图。");

            // 任务栏必须完整位于当前屏幕范围内，避免自动隐藏时把旁边内容当作任务栏。
            long screenLeft = GetSystemMetrics(76), screenTop = GetSystemMetrics(77);
            long screenRight = screenLeft + GetSystemMetrics(78), screenBottom = screenTop + GetSystemMetrics(79);
            if (rectangle.Left < screenLeft || rectangle.Top < screenTop || rectangle.Right > screenRight || rectangle.Bottom > screenBottom)
                throw new InvalidOperationException("任务栏未完整显示在屏幕内，请先手动展开任务栏。未生成截图。");

            var image = new Bitmap((int)width, (int)height, PixelFormat.Format24bppRgb);
            try {
                using (Graphics graphics = Graphics.FromImage(image)) {
                    graphics.Clear(Color.Magenta);
                    IntPtr destination = graphics.GetHdc();
                    IntPtr source = IntPtr.Zero;
                    try {
                        SetLastError(0);
                        source = GetWindowDC(window);
                        if (source == IntPtr.Zero) throw Failure("读取真实任务栏画面");
                        SetLastError(0);
                        // 只读取任务栏自身矩形；不读取整张桌面，不发送窗口消息。
                        if (!BitBlt(destination, 0, 0, (int)width, (int)height, source, 0, 0, 0x40CC0020))
                            throw Failure("复制真实任务栏像素");
                    } finally {
                        if (source != IntPtr.Zero) ReleaseDC(window, source);
                        graphics.ReleaseHdc(destination);
                    }
                }
                Rect after;
                if (!GetWindowRect(window, out after) || after.Left != rectangle.Left || after.Top != rectangle.Top
                    || after.Right != rectangle.Right || after.Bottom != rectangle.Bottom)
                    throw new InvalidOperationException("捕获期间任务栏位置发生变化，请保持任务栏展开后重试。未生成截图。");

                var histogram = new Dictionary<int, int>();
                var bounds = new Rectangle(0, 0, image.Width, image.Height);
                BitmapData data = image.LockBits(bounds, ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
                int largest = 0, minimum = 255, maximum = 0;
                try {
                    var row = new byte[image.Width * 3];
                    for (int y = 0; y < image.Height; ++y) {
                        Marshal.Copy(IntPtr.Add(data.Scan0, y * data.Stride), row, 0, row.Length);
                        for (int x = 0; x < row.Length; x += 3) {
                            int color = row[x] | (row[x + 1] << 8) | (row[x + 2] << 16);
                            int count;
                            histogram.TryGetValue(color, out count);
                            histogram[color] = ++count;
                            if (count > largest) largest = count;
                            int brightness = (row[x] + row[x + 1] + row[x + 2]) / 3;
                            minimum = Math.Min(minimum, brightness); maximum = Math.Max(maximum, brightness);
                        }
                    }
                } finally { image.UnlockBits(data); }
                long details = width * height - largest;
                int untouched;
                histogram.TryGetValue(0xFF00FF, out untouched);
                if (untouched > Math.Max(16L, width * height / 1000))
                    throw new InvalidOperationException("任务栏像素未被完整复制，已丢弃画面。请保持任务栏可见后重试。");
                if (histogram.Count < 2 || details < 16 || maximum - minimum < 12)
                    throw new InvalidOperationException("捕获结果为空白、单色或缺少有效任务栏细节，已丢弃画面。请在自己的正常 Windows 桌面重试。");

                return new TeamSpeakTaskbarCaptureResultV30 {
                    Image = image, Left = rectangle.Left, Top = rectangle.Top,
                    Width = image.Width, Height = image.Height, ColorCount = histogram.Count, DetailPixels = details
                };
            } catch { image.Dispose(); throw; }
        } finally { SetThreadDpiAwarenessContext(previousDpi); }
    }
}
'@
    }

    $taskbar = [TeamSpeakTaskbarCaptureNativeV30]::FindWindow('Shell_TrayWnd', $null)
    if ($taskbar -eq [IntPtr]::Zero) {
        throw '当前桌面没有可访问的 Windows 任务栏。请在用户自己的正常 Windows 桌面运行此脚本；隔离桌面无法生成真实任务栏截图。'
    }

    [uint32]$shellProcessId = 0
    [void][TeamSpeakTaskbarCaptureNativeV30]::GetWindowThreadProcessId($taskbar, [ref]$shellProcessId)
    $shellProcess = Get-Process -Id $shellProcessId -ErrorAction Stop
    $currentSession = [Diagnostics.Process]::GetCurrentProcess().SessionId
    if ($shellProcess.ProcessName -ne 'explorer' -or $shellProcess.SessionId -ne $currentSession) {
        throw '当前任务栏不属于本用户会话的 Windows 桌面，已停止捕获。'
    }

    $matchingProcesses = @()
    foreach ($candidate in @(Get-Process -Name 'ts3client_win64' -ErrorAction SilentlyContinue)) {
        try {
            if ($candidate.SessionId -eq $currentSession -and
                [string]::Equals($candidate.Path, $clientPath, [StringComparison]::OrdinalIgnoreCase)) {
                $matchingProcesses += $candidate
            }
        } catch { }
    }
    if ($matchingProcesses.Count -eq 0) {
        throw ('未找到从本版目录运行且可读取的客户端。请先手动运行 ' + $clientPath + '，切好希望验证的状态后再运行脚本。')
    }

    $capture = [TeamSpeakTaskbarCaptureNativeV30]::Capture($taskbar)
    $stillRunning = $false
    foreach ($candidate in $matchingProcesses) {
        try { $candidate.Refresh(); if (-not $candidate.HasExited) { $stillRunning = $true } } catch { }
    }
    if (-not $stillRunning) { throw '本版客户端已退出，已丢弃本次捕获。' }

    $screenshots = [IO.Path]::GetFullPath((Join-Path $versionRoot 'screenshots'))
    if (-not [string]::Equals([IO.Path]::GetDirectoryName($screenshots), $versionRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw '截图目录不在本版本根目录下，已停止写入。'
    }
    if (Test-Path -LiteralPath $screenshots) {
        $directory = Get-Item -LiteralPath $screenshots -Force
        if (-not $directory.PSIsContainer -or ($directory.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw '截图目录不是普通版本内文件夹，已停止写入。'
        }
    } else { [void](New-Item -ItemType Directory -Path $screenshots) }

    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
    $unique = [Guid]::NewGuid().ToString('N')
    $savedFile = Join-Path $screenshots ('03-taskbar-tray-real-' + $stamp + '-' + $unique.Substring(0, 8) + '.png')
    $temporaryFile = Join-Path $screenshots ('.taskbar-capture-' + $unique + '.tmp')
    $stream = [IO.File]::Open($temporaryFile, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try { $capture.Image.Save($stream, [Drawing.Imaging.ImageFormat]::Png) } finally { $stream.Dispose() }
    # 两参数移动遇到同名目标会失败，不会覆盖任何已有截图。
    [IO.File]::Move($temporaryFile, $savedFile)
    $temporaryFile = $null
    Write-Output ('已保存真实任务栏截图：' + $savedFile)
    Write-Output ('截图范围为任务栏自身矩形，大小 ' + $capture.Width + '×' + $capture.Height + ' 像素；客户端状态由用户事先手动选择。')
} catch {
    Write-Host ('未生成截图：' + $_.Exception.Message)
    exit 1
} finally {
    if ($capture) { $capture.Dispose() }
    # 只清理本次尚未提交的临时文件，不修改任何旧图。
    if ($temporaryFile -and (Test-Path -LiteralPath $temporaryFile -PathType Leaf)) {
        Remove-Item -LiteralPath $temporaryFile -Force -ErrorAction SilentlyContinue
    }
}
