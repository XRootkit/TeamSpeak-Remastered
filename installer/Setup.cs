// TeamSpeak Remastered 安装程序（作者 @Rootkit）
// 客户端压缩包附加在本 exe 末尾：[zip 数据][8 字节 zip 长度][8 字节标记 TSRPKG01]。
// 默认安装到 %LOCALAPPDATA%\Programs\TeamSpeak Remastered，不需要管理员权限；
// 不读取、不修改用户配置（%APPDATA%\TS3Client），卸载时同样保留用户配置。
using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

[assembly: AssemblyTitle("TeamSpeak Remastered 安装程序")]
[assembly: AssemblyProduct("TeamSpeak Remastered")]
[assembly: AssemblyCompany("@Rootkit")]
[assembly: AssemblyVersion("3.7.11.0")]
[assembly: AssemblyFileVersion("3.7.11.0")]

static class Product
{
    public const string Name = "TeamSpeak Remastered";
    public const string Version = "3.7.11";
    public const string Author = "@Rootkit";
    public const string ExeName = "ts3client_win64.exe";
    public const string UninstallKey = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\TeamSpeakRemastered";
}

// 只读暴露本 exe 末尾的 zip 数据段
sealed class SegmentStream : Stream
{
    readonly Stream inner; readonly long start; readonly long length; long position;
    public SegmentStream(Stream inner, long start, long length) { this.inner = inner; this.start = start; this.length = length; }
    public override bool CanRead { get { return true; } }
    public override bool CanSeek { get { return true; } }
    public override bool CanWrite { get { return false; } }
    public override long Length { get { return length; } }
    public override long Position { get { return position; } set { position = value; } }
    public override void Flush() { }
    public override int Read(byte[] buffer, int offset, int count)
    {
        long left = length - position;
        if (left <= 0) return 0;
        if (count > left) count = (int)left;
        inner.Position = start + position;
        int read = inner.Read(buffer, offset, count);
        position += read;
        return read;
    }
    public override long Seek(long offset, SeekOrigin origin)
    {
        if (origin == SeekOrigin.Begin) position = offset;
        else if (origin == SeekOrigin.Current) position += offset;
        else position = length + offset;
        return position;
    }
    public override void SetLength(long value) { throw new NotSupportedException(); }
    public override void Write(byte[] buffer, int offset, int count) { throw new NotSupportedException(); }
}

sealed class SetupForm : Form
{
    static readonly Color Back = Color.FromArgb(17, 18, 22), Surface = Color.FromArgb(31, 34, 40), Text1 = Color.FromArgb(228, 230, 234),
        Muted = Color.FromArgb(138, 144, 155), Accent = Color.FromArgb(110, 114, 245);
    readonly TextBox pathBox = new TextBox();
    readonly CheckBox desktop = new CheckBox(), startMenu = new CheckBox(), launch = new CheckBox();
    readonly ProgressBar progress = new ProgressBar();
    readonly Label status = new Label();
    readonly Button install = new Button(), browse = new Button(), cancel = new Button();
    bool busy, finished;

    public SetupForm()
    {
        Text = Product.Name + " " + Product.Version + " 安装程序";
        try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }
        FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size(560, 360);
        BackColor = Back; ForeColor = Text1;
        Font = new Font("Microsoft YaHei UI", 9.5f);

        var title = new Label { Text = Product.Name, Font = new Font("Microsoft YaHei UI", 18f, FontStyle.Bold), AutoSize = true, Location = new Point(28, 22) };
        var sub = new Label { Text = "TeamSpeak 3 客户端非官方重制版 · " + Product.Version + " · 作者 " + Product.Author, ForeColor = Muted, AutoSize = true, Location = new Point(30, 62) };
        var where = new Label { Text = "安装位置", AutoSize = true, Location = new Point(30, 104) };
        pathBox.Location = new Point(30, 128); pathBox.Size = new Size(410, 26);
        pathBox.BackColor = Surface; pathBox.ForeColor = Text1; pathBox.BorderStyle = BorderStyle.FixedSingle;
        pathBox.Text = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", Product.Name);
        Style(browse, "浏览…", false); browse.Location = new Point(450, 126); browse.Size = new Size(80, 28);
        browse.Click += delegate { using (var d = new FolderBrowserDialog { Description = "选择安装位置", SelectedPath = pathBox.Text }) if (d.ShowDialog(this) == DialogResult.OK) pathBox.Text = Path.Combine(d.SelectedPath, Product.Name); };
        Check(desktop, "创建桌面快捷方式", 170); Check(startMenu, "创建开始菜单快捷方式", 196); Check(launch, "安装完成后启动", 222);
        var note = new Label { Text = "不会读取或修改你的配置（身份、书签、设置都在 %APPDATA%\\TS3Client）。", ForeColor = Muted, AutoSize = false, Size = new Size(500, 20), Location = new Point(30, 252) };
        progress.Location = new Point(30, 280); progress.Size = new Size(500, 8); progress.Visible = false;
        status.Location = new Point(30, 294); status.Size = new Size(500, 20); status.ForeColor = Muted;
        Style(install, "安装", true); install.Location = new Point(430, 316); install.Size = new Size(100, 32);
        Style(cancel, "取消", false); cancel.Location = new Point(320, 316); cancel.Size = new Size(100, 32);
        install.Click += delegate { if (finished) Close(); else Start(); };
        cancel.Click += delegate { Close(); };
        Controls.AddRange(new Control[] { title, sub, where, pathBox, browse, desktop, startMenu, launch, note, progress, status, install, cancel });
        AcceptButton = install;
        FormClosing += (s, e) => { if (busy) e.Cancel = true; };
    }

    void Style(Button b, string text, bool primary)
    {
        b.Text = text; b.FlatStyle = FlatStyle.Flat; b.Cursor = Cursors.Hand;
        b.BackColor = primary ? Accent : Surface; b.ForeColor = primary ? Color.White : Text1;
        b.FlatAppearance.BorderColor = primary ? Accent : Color.FromArgb(42, 45, 53);
    }
    void Check(CheckBox c, string text, int y) { c.Text = text; c.Checked = true; c.AutoSize = true; c.Location = new Point(30, y); c.ForeColor = Text1; }

    void Start()
    {
        string target = pathBox.Text.Trim();
        if (target.Length == 0) return;
        if (IsClientRunning(target)) { MessageBox.Show(this, "请先完全退出正在运行的 " + Product.Name + "，再继续安装。", Text, MessageBoxButtons.OK, MessageBoxIcon.Warning); return; }
        if (Directory.Exists(target) && Directory.GetFileSystemEntries(target).Length > 0 &&
            MessageBox.Show(this, "安装位置已有文件，将覆盖其中的客户端文件（你的配置不在这里，不受影响）。继续吗？", Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
        busy = true;
        foreach (Control c in new Control[] { pathBox, browse, desktop, startMenu, launch, install, cancel }) c.Enabled = false;
        progress.Visible = true;
        bool makeDesktop = desktop.Checked, makeStart = startMenu.Checked, run = launch.Checked;
        var worker = new Thread(() =>
        {
            string error = null;
            try { Install(target, makeDesktop, makeStart, Report); }
            catch (Exception ex) { error = ex.Message; }
            BeginInvoke((Action)(() => Done(target, error, run)));
        });
        worker.IsBackground = true;
        worker.Start();
    }

    void Report(int value, string text) { BeginInvoke((Action)(() => { progress.Value = Math.Max(0, Math.Min(100, value)); status.Text = text; })); }

    public static void Install(string target, bool makeDesktop, bool makeStart, Action<int, string> report)
    {
        if (report == null) report = delegate { };
        string self = Application.ExecutablePath;
        using (var file = new FileStream(self, FileMode.Open, FileAccess.Read, FileShare.Read))
        {
            var tail = new byte[16];
            file.Seek(-16, SeekOrigin.End);
            file.Read(tail, 0, 16);
            if (Encoding.ASCII.GetString(tail, 8, 8) != "TSRPKG01") throw new InvalidDataException("安装包已损坏：找不到客户端数据，请重新下载。");
            long size = BitConverter.ToInt64(tail, 0);
            using (var zip = new ZipArchive(new SegmentStream(file, file.Length - 16 - size, size), ZipArchiveMode.Read))
            {
                Directory.CreateDirectory(target);
                string root = Path.GetFullPath(target).TrimEnd('\\') + "\\";
                int total = zip.Entries.Count, done = 0;
                foreach (ZipArchiveEntry entry in zip.Entries)
                {
                    done++;
                    // 去掉压缩包最外层目录
                    string name = entry.FullName.Replace('/', '\\');
                    int slash = name.IndexOf('\\');
                    if (slash < 0) continue;
                    name = name.Substring(slash + 1);
                    if (name.Length == 0) continue;
                    string path = Path.GetFullPath(Path.Combine(target, name));
                    if (!path.StartsWith(root, StringComparison.OrdinalIgnoreCase)) continue;
                    if (name.EndsWith("\\")) { Directory.CreateDirectory(path); continue; }
                    Directory.CreateDirectory(Path.GetDirectoryName(path));
                    entry.ExtractToFile(path, true);
                    if (done % 8 == 0 || done == total) report(done * 95 / total, "正在复制文件（" + done + " / " + total + "）");
                }
            }
        }
        string exe = Path.Combine(target, Product.ExeName);
        if (!File.Exists(exe)) throw new FileNotFoundException("安装后找不到 " + Product.ExeName);
        report(96, "正在创建快捷方式…");
        string desktopLink = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), Product.Name + ".lnk");
        string startLink = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Programs), Product.Name + ".lnk");
        if (makeDesktop) Shortcut(desktopLink, exe, target);
        if (makeStart) Shortcut(startLink, exe, target);
        report(98, "正在登记卸载信息…");
        string uninstall = Path.Combine(target, "卸载 " + Product.Name + ".cmd");
        File.WriteAllText(uninstall, UninstallScript(target, desktopLink, startLink), new UTF8Encoding(false));
        using (RegistryKey key = Registry.CurrentUser.CreateSubKey(Product.UninstallKey))
        {
            key.SetValue("DisplayName", Product.Name);
            key.SetValue("DisplayVersion", Product.Version);
            key.SetValue("Publisher", Product.Author);
            key.SetValue("DisplayIcon", exe);
            key.SetValue("InstallLocation", target);
            key.SetValue("UninstallString", "\"" + uninstall + "\"");
            key.SetValue("NoModify", 1, RegistryValueKind.DWord);
            key.SetValue("NoRepair", 1, RegistryValueKind.DWord);
        }
        report(100, "安装完成");
    }

    static string UninstallScript(string target, string desktopLink, string startLink)
    {
        // 只删除程序目录、快捷方式与卸载登记；用户配置（%APPDATA%\TS3Client）保留
        var s = new StringBuilder();
        s.AppendLine("@echo off");
        s.AppendLine("chcp 65001 >nul");
        s.AppendLine("echo 即将卸载 " + Product.Name + "（你的配置与书签会保留）。");
        s.AppendLine("tasklist /fi \"imagename eq " + Product.ExeName + "\" | find /i \"" + Product.ExeName + "\" >nul && (echo 请先退出客户端再卸载。& pause & exit /b 1)");
        s.AppendLine("choice /m \"确定卸载吗\"");
        s.AppendLine("if errorlevel 2 exit /b 0");
        s.AppendLine("del /f /q \"" + desktopLink + "\" 2>nul");
        s.AppendLine("del /f /q \"" + startLink + "\" 2>nul");
        s.AppendLine("reg delete \"HKCU\\" + Product.UninstallKey + "\" /f >nul 2>nul");
        s.AppendLine("cd /d \"%TEMP%\"");
        s.AppendLine("start \"\" /b cmd /c \"ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + target + "\"\"");
        s.AppendLine("echo 已卸载。");
        return s.ToString();
    }

    static void Shortcut(string link, string exe, string workDir)
    {
        Type type = Type.GetTypeFromProgID("WScript.Shell");
        object shell = Activator.CreateInstance(type);
        object shortcut = type.InvokeMember("CreateShortcut", BindingFlags.InvokeMethod, null, shell, new object[] { link });
        Type st = shortcut.GetType();
        st.InvokeMember("TargetPath", BindingFlags.SetProperty, null, shortcut, new object[] { exe });
        st.InvokeMember("WorkingDirectory", BindingFlags.SetProperty, null, shortcut, new object[] { workDir });
        st.InvokeMember("IconLocation", BindingFlags.SetProperty, null, shortcut, new object[] { exe + ",0" });
        st.InvokeMember("Description", BindingFlags.SetProperty, null, shortcut, new object[] { Product.Name });
        st.InvokeMember("Save", BindingFlags.InvokeMethod, null, shortcut, null);
    }

    static bool IsClientRunning(string target)
    {
        string exe = Path.Combine(target, Product.ExeName);
        foreach (Process p in Process.GetProcessesByName("ts3client_win64"))
        {
            try { if (string.Equals(p.MainModule.FileName, exe, StringComparison.OrdinalIgnoreCase)) return true; } catch { }
        }
        return false;
    }

    void Done(string target, string error, bool run)
    {
        busy = false;
        cancel.Visible = false;
        install.Enabled = true;
        if (error != null)
        {
            status.ForeColor = Color.FromArgb(229, 83, 75);
            status.Text = "安装失败：" + error;
            install.Text = "关闭"; finished = true;
            return;
        }
        status.Text = "安装完成：" + target;
        install.Text = "完成"; finished = true;
        if (run) { try { Process.Start(new ProcessStartInfo(Path.Combine(target, Product.ExeName)) { WorkingDirectory = target }); } catch { } }
    }
}

static class Program
{
    // 静默安装：Setup.exe /silent [/dir=安装位置] [/nodesktop] [/nostartmenu]，退出码 0 表示成功
    [STAThread]
    static int Main(string[] args)
    {
        bool silent = false, makeDesktop = true, makeStart = true;
        string dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", Product.Name);
        foreach (string arg in args)
        {
            string a = arg.Trim();
            if (a.Equals("/silent", StringComparison.OrdinalIgnoreCase)) silent = true;
            else if (a.StartsWith("/dir=", StringComparison.OrdinalIgnoreCase)) dir = a.Substring(5).Trim('"');
            else if (a.Equals("/nodesktop", StringComparison.OrdinalIgnoreCase)) makeDesktop = false;
            else if (a.Equals("/nostartmenu", StringComparison.OrdinalIgnoreCase)) makeStart = false;
        }
        if (silent)
        {
            try { SetupForm.Install(dir, makeDesktop, makeStart, null); return 0; }
            catch (Exception ex) { Console.Error.WriteLine("安装失败：" + ex.Message); return 1; }
        }
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new SetupForm());
        return 0;
    }
}
