using System.Diagnostics;
using System.Net.Http;
using System.Text;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

namespace MassageChairHMIStudio;

internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        if (args.Contains("--self-test", StringComparer.OrdinalIgnoreCase))
            return DesktopSelfTest.Run(args);
        if (args.Contains("--version", StringComparer.OrdinalIgnoreCase))
        {
            MessageBox.Show("按摩椅 HMI Studio 0.1.0", "版本");
            return 0;
        }
        ApplicationConfiguration.Initialize();
        Application.Run(new StudioForm(args));
        return 0;
    }
}

internal static class DesktopSelfTest
{
    public static int Run(string[] args)
    {
        try
        {
            var root = Path.Combine(AppContext.BaseDirectory, "Resources");
            string[] required =
            [
                Path.Combine("tools", "hmi_studio", "server.py"),
                Path.Combine("tools", "hmi_studio", "static", "index.html"),
                Path.Combine("tools", "uipkg_tool.py"),
                Path.Combine("docs", "contracts", "ui_semantic_registry_v1.yaml"),
                Path.Combine("examples", "itsu_ui", "project.yaml"),
            ];
            foreach (var relative in required)
                if (!File.Exists(Path.Combine(root, relative))) throw new FileNotFoundException(relative);

            var explicitPython = ValueAfter(args, "--python") ?? Environment.GetEnvironmentVariable("HMI_STUDIO_PYTHON");
            var candidates = new List<(string File, string[] Prefix)>();
            if (!string.IsNullOrWhiteSpace(explicitPython)) candidates.Add((explicitPython, []));
            candidates.Add((Path.Combine(root, "python", "python.exe"), []));
            candidates.Add(("py.exe", ["-3"]));
            candidates.Add(("python.exe", []));
            foreach (var candidate in candidates)
            {
                try
                {
                    var info = new ProcessStartInfo(candidate.File) { UseShellExecute = false, CreateNoWindow = true };
                    foreach (var prefix in candidate.Prefix) info.ArgumentList.Add(prefix);
                    info.ArgumentList.Add("-c");
                    info.ArgumentList.Add("import sys; raise SystemExit(0 if sys.version_info >= (3,9) else 9)");
                    using var process = Process.Start(info);
                    process?.WaitForExit(5000);
                    if (process?.ExitCode == 0) return 0;
                }
                catch { }
            }
            return 3;
        }
        catch { return 2; }
    }

    private static string? ValueAfter(string[] args, string name)
    {
        for (var i = 0; i + 1 < args.Length; i++) if (args[i].Equals(name, StringComparison.OrdinalIgnoreCase)) return args[i + 1];
        return null;
    }
}

internal sealed class PythonCommand
{
    public required string FileName { get; init; }
    public List<string> Prefix { get; init; } = [];
    public required string Label { get; init; }
}

internal sealed class StudioForm : Form
{
    private const string AppName = "按摩椅 HMI Studio";
    private readonly WebView2 webView = new() { Dock = DockStyle.Fill, Visible = false };
    private readonly Label loading = new() { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleCenter, Font = new Font("Microsoft YaHei UI", 15), Text = "正在启动本机 Studio 核心…" };
    private readonly string resourceRoot;
    private readonly string projectPath;
    private readonly string outputPath;
    private readonly string templatePath;
    private readonly string logPath;
    private readonly string? explicitPython;
    private Process? server;
    private Uri? serverUri;
    private bool closing;

    public StudioForm(string[] args)
    {
        Text = AppName;
        Width = 1440;
        Height = 920;
        MinimumSize = new Size(1100, 720);
        StartPosition = FormStartPosition.CenterScreen;

        var options = ParseOptions(args);
        resourceRoot = Path.Combine(AppContext.BaseDirectory, "Resources");
        var home = Environment.GetEnvironmentVariable("HMI_STUDIO_HOME");
        if (string.IsNullOrWhiteSpace(home))
            home = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "MassageChairHMIStudio");
        projectPath = options.GetValueOrDefault("project") ?? Path.Combine(home, "workspace");
        outputPath = options.GetValueOrDefault("output") ?? Path.Combine(home, "output");
        templatePath = options.GetValueOrDefault("template") ?? Path.Combine(resourceRoot, "examples", "itsu_ui");
        explicitPython = options.GetValueOrDefault("python");
        var logDir = Path.Combine(home, "logs");
        Directory.CreateDirectory(logDir);
        Directory.CreateDirectory(outputPath);
        logPath = Path.Combine(logDir, "desktop.log");

        Controls.Add(webView);
        Controls.Add(loading);
        MainMenuStrip = CreateMenu();
        Controls.Add(MainMenuStrip);
        FormClosing += (_, _) => StopServer();
        Shown += async (_, _) => await StartAsync();
    }

    private static Dictionary<string, string?> ParseOptions(string[] args)
    {
        var result = new Dictionary<string, string?>(StringComparer.OrdinalIgnoreCase);
        for (var index = 0; index < args.Length; index++)
        {
            var arg = args[index];
            if (arg is "--self-test" or "--version") { result[arg[2..]] = "true"; continue; }
            if (arg is not ("--project" or "--output" or "--template" or "--python"))
                throw new ArgumentException($"未知参数：{arg}");
            if (++index >= args.Length) throw new ArgumentException($"{arg} 缺少路径参数");
            result[arg[2..]] = Path.GetFullPath(Environment.ExpandEnvironmentVariables(args[index]));
        }
        return result;
    }

    private MenuStrip CreateMenu()
    {
        var menu = new MenuStrip();
        var file = new ToolStripMenuItem("文件(&F)");
        file.DropDownItems.Add("打开工程目录", null, (_, _) => OpenFolder(projectPath));
        file.DropDownItems.Add("打开输出目录", null, (_, _) => OpenFolder(outputPath));
        file.DropDownItems.Add(new ToolStripSeparator());
        file.DropDownItems.Add("重新载入", null, (_, _) => { if (serverUri != null) webView.CoreWebView2?.Navigate(serverUri.ToString()); });
        file.DropDownItems.Add(new ToolStripSeparator());
        file.DropDownItems.Add("退出", null, (_, _) => Close());
        menu.Items.Add(file);
        return menu;
    }

    private static void OpenFolder(string path)
    {
        Directory.CreateDirectory(path);
        Process.Start(new ProcessStartInfo("explorer.exe", path) { UseShellExecute = true });
    }

    private async Task StartAsync()
    {
        try
        {
            ValidateResources();
            var python = FindPython();
            await webView.EnsureCoreWebView2Async();
            ConfigureWebView();
            StartServer(python);
        }
        catch (Exception error)
        {
            Fatal(error);
        }
    }

    private void ValidateResources()
    {
        string[] required =
        [
            Path.Combine("tools", "hmi_studio", "server.py"),
            Path.Combine("tools", "hmi_studio", "static", "index.html"),
            Path.Combine("tools", "uipkg_tool.py"),
            Path.Combine("docs", "contracts", "ui_semantic_registry_v1.yaml"),
            Path.Combine("examples", "itsu_ui", "project.yaml"),
        ];
        foreach (var relative in required)
            if (!File.Exists(Path.Combine(resourceRoot, relative)))
                throw new FileNotFoundException($"桌面程序资源不完整：{relative}");
    }

    private PythonCommand FindPython()
    {
        var candidates = new List<PythonCommand>();
        AddPython(candidates, explicitPython);
        AddPython(candidates, Environment.GetEnvironmentVariable("HMI_STUDIO_PYTHON"));
        AddPython(candidates, Path.Combine(resourceRoot, "python", "python.exe"), "bundled Python");
        var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        if (Directory.Exists(Path.Combine(local, "Programs", "Python")))
            foreach (var exe in Directory.GetFiles(Path.Combine(local, "Programs", "Python"), "python.exe", SearchOption.AllDirectories)) AddPython(candidates, exe);
        candidates.Add(new PythonCommand { FileName = "py.exe", Prefix = ["-3"], Label = "Python Launcher" });
        candidates.Add(new PythonCommand { FileName = "python.exe", Label = "PATH 中的 python.exe" });

        foreach (var candidate in candidates)
        {
            try
            {
                using var process = Process.Start(MakeStartInfo(candidate, ["-c", "import sys; raise SystemExit(0 if sys.version_info >= (3,9) else 9)"]));
                process?.WaitForExit(5000);
                if (process?.ExitCode == 0) return candidate;
            }
            catch { }
        }
        throw new InvalidOperationException("未找到 Python 3.9 或更高版本。请安装 Python，或设置 HMI_STUDIO_PYTHON/使用 --python 指定解释器。");
    }

    private static void AddPython(List<PythonCommand> list, string? path, string? label = null)
    {
        if (string.IsNullOrWhiteSpace(path) || !File.Exists(path)) return;
        list.Add(new PythonCommand { FileName = path, Label = label ?? path });
    }

    private static ProcessStartInfo MakeStartInfo(PythonCommand python, IEnumerable<string> arguments)
    {
        var info = new ProcessStartInfo
        {
            FileName = python.FileName,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
        };
        foreach (var value in python.Prefix.Concat(arguments)) info.ArgumentList.Add(value);
        return info;
    }

    private void ConfigureWebView()
    {
        var core = webView.CoreWebView2 ?? throw new InvalidOperationException("WebView2 初始化失败");
        core.Settings.AreDevToolsEnabled = true;
        core.NavigationStarting += (_, e) =>
        {
            if (serverUri == null) return;
            if (!Uri.TryCreate(e.Uri, UriKind.Absolute, out var uri) || uri.Scheme != serverUri.Scheme || uri.Host != serverUri.Host || uri.Port != serverUri.Port)
                e.Cancel = true;
        };
        core.DownloadStarting += (_, e) =>
        {
            using var dialog = new SaveFileDialog
            {
                FileName = Path.GetFileName(e.ResultFilePath),
                InitialDirectory = outputPath,
                OverwritePrompt = true,
            };
            if (dialog.ShowDialog(this) == DialogResult.OK)
            {
                e.ResultFilePath = dialog.FileName;
                e.Handled = true;
            }
            else e.Cancel = true;
        };
    }

    private void StartServer(PythonCommand python)
    {
        var serverScript = Path.Combine(resourceRoot, "tools", "hmi_studio", "server.py");
        var args = new[]
        {
            "-u", "-B", serverScript,
            "--project", projectPath,
            "--output", outputPath,
            "--template", templatePath,
            "--host", "127.0.0.1",
            "--port", "0",
            "--no-browser",
        };
        var info = MakeStartInfo(python, args);
        info.WorkingDirectory = resourceRoot;
        info.Environment["PYTHONUNBUFFERED"] = "1";
        info.Environment["PYTHONDONTWRITEBYTECODE"] = "1";
        server = new Process { StartInfo = info, EnableRaisingEvents = true };
        server.OutputDataReceived += (_, e) => { if (e.Data != null) { Log(e.Data); if (e.Data.StartsWith("HMI Studio: ")) BeginInvoke(new Action(async () => await ServerAnnouncedAsync(new Uri(e.Data[12..].Trim())))); } };
        server.ErrorDataReceived += (_, e) => { if (e.Data != null) Log(e.Data); };
        server.Exited += (_, _) => { if (!closing) BeginInvoke(new Action(() => Fatal(new InvalidOperationException($"Studio 核心进程退出。日志：{logPath}")))); };
        if (!server.Start()) throw new InvalidOperationException("无法启动 Studio 核心进程");
        server.BeginOutputReadLine();
        server.BeginErrorReadLine();
        Log($"desktop: launched {python.Label} pid={server.Id}");
    }

    private async Task ServerAnnouncedAsync(Uri uri)
    {
        if (serverUri != null) return;
        serverUri = uri;
        using var client = new HttpClient { Timeout = TimeSpan.FromSeconds(1) };
        for (var attempt = 0; attempt < 80; attempt++)
        {
            try
            {
                using var response = await client.GetAsync(new Uri(uri, "api/bootstrap"));
                if (response.IsSuccessStatusCode)
                {
                    webView.Source = uri;
                    loading.Visible = false;
                    webView.Visible = true;
                    Text = $"{AppName} — {Path.GetFileName(projectPath)}";
                    return;
                }
            }
            catch { }
            await Task.Delay(100);
        }
        Fatal(new TimeoutException("Studio 核心服务启动超时。"));
    }

    private void Log(string line)
    {
        try { File.AppendAllText(logPath, line + Environment.NewLine, Encoding.UTF8); } catch { }
    }

    private void StopServer()
    {
        if (closing) return;
        closing = true;
        try { if (server is { HasExited: false }) server.Kill(entireProcessTree: true); } catch { }
        webView.Dispose();
    }

    private void Fatal(Exception error)
    {
        loading.Text = error.Message;
        MessageBox.Show(this, error.Message, $"{AppName} 无法启动", MessageBoxButtons.OK, MessageBoxIcon.Error);
        Close();
    }
}
