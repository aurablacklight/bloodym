using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

namespace BloodymSignIn;

internal static class Program
{
    internal const string StartUrl = "https://accounts.google.com/ServiceLogin?service=youtube&continue=https%3A%2F%2Fmusic.youtube.com%2F";
    private static readonly byte[] Entropy = Encoding.ASCII.GetBytes("bloodym-ytm-session-v1");

    [STAThread]
    private static int Main(string[] args)
    {
        if (args.Length != 1 || args[0] != "signin" || !AskedByBloodym())
        {
            Console.Error.WriteLine("bloodym-signin is started by bloodym");
            return 2;
        }
        ApplicationConfiguration.Initialize();
        using var form = new SignInForm();
        Application.Run(form);
        return form.SignedIn ? 0 : 1;
    }

    private static bool AskedByBloodym()
    {
        string? self = Environment.ProcessPath;
        if (string.IsNullOrEmpty(self)) return false;
        string? dir = Path.GetDirectoryName(self);
        if (string.IsNullOrEmpty(dir)) return false;
        string expected = Path.GetFullPath(Path.Combine(dir, "bloodym-gui.exe"));
        int parentPid = GetParentProcessId(Environment.ProcessId);
        if (parentPid <= 0) return false;
        try
        {
            using Process parent = Process.GetProcessById(parentPid);
            string? actual = parent.MainModule?.FileName;
            return !string.IsNullOrEmpty(actual) && string.Equals(Path.GetFullPath(actual), expected, StringComparison.OrdinalIgnoreCase);
        }
        catch
        {
            return false;
        }
    }

    internal static bool SaveSessionDpapi(string cookie)
    {
        string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        if (string.IsNullOrEmpty(local)) return false;
        string dir = Path.Combine(local, "bloodym");
        Directory.CreateDirectory(dir);
        string dest = Path.Combine(dir, "session.dpapi");
        string tmp = $"{dest}.tmp.{Environment.ProcessId}";
        byte[] plain = Encoding.UTF8.GetBytes(cookie);
        try
        {
            byte[] encrypted = ProtectedData.Protect(plain, Entropy, DataProtectionScope.CurrentUser);
            File.WriteAllBytes(tmp, encrypted);
            File.Move(tmp, dest, overwrite: true);
            return true;
        }
        catch
        {
            try { if (File.Exists(tmp)) File.Delete(tmp); } catch { }
            return false;
        }
        finally
        {
            CryptographicOperations.ZeroMemory(plain);
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct PROCESS_BASIC_INFORMATION
    {
        public IntPtr Reserved1;
        public IntPtr PebBaseAddress;
        public IntPtr Reserved2_0;
        public IntPtr Reserved2_1;
        public IntPtr UniqueProcessId;
        public IntPtr InheritedFromUniqueProcessId;
    }

    [DllImport("ntdll.dll")]
    private static extern int NtQueryInformationProcess(IntPtr handle, int cls, ref PROCESS_BASIC_INFORMATION info, int len, out int retLen);

    private static int GetParentProcessId(int pid)
    {
        using Process self = Process.GetProcessById(pid);
        PROCESS_BASIC_INFORMATION pbi = default;
        if (NtQueryInformationProcess(self.Handle, 0, ref pbi, Marshal.SizeOf(pbi), out _) != 0) return -1;
        return pbi.InheritedFromUniqueProcessId.ToInt32();
    }
}

internal sealed class SignInForm : Form
{
    private readonly WebView2 _web = new() { Dock = DockStyle.Fill };
    private readonly string _profileDir = Path.Combine(Path.GetTempPath(), $"bloodym-signin-{Guid.NewGuid():N}");
    private uint _browserPid;
    public bool SignedIn { get; private set; }

    public SignInForm()
    {
        Text = "Sign in to YouTube Music";
        Width = 520;
        Height = 720;
        StartPosition = FormStartPosition.CenterScreen;
        Controls.Add(_web);
        Load += OnLoadAsync;
        FormClosed += (_, _) => CleanupProfile();
    }

    private async void OnLoadAsync(object? sender, EventArgs e)
    {
        try
        {
            Directory.CreateDirectory(_profileDir);
            var env = await CoreWebView2Environment.CreateAsync(null, _profileDir);
            await _web.EnsureCoreWebView2Async(env);
            var core = _web.CoreWebView2;
            _browserPid = core.BrowserProcessId;
            core.Settings.AreHostObjectsAllowed = false;
            core.Settings.IsWebMessageEnabled = false;
            core.Settings.AreDevToolsEnabled = false;
            core.Settings.AreDefaultContextMenusEnabled = false;
            core.NavigationStarting += OnNavigationStarting;
            core.NewWindowRequested += OnNewWindowRequested;
            core.NavigationCompleted += OnNavigationCompleted;
            core.Navigate(Program.StartUrl);
        }
        catch
        {
            Close();
        }
    }

    private static bool IsHttps(string uri) => Uri.TryCreate(uri, UriKind.Absolute, out var parsed) && parsed.Scheme == Uri.UriSchemeHttps;

    private static void OnNavigationStarting(object? sender, CoreWebView2NavigationStartingEventArgs e)
    {
        if (!IsHttps(e.Uri)) e.Cancel = true;
    }

    private void OnNewWindowRequested(object? sender, CoreWebView2NewWindowRequestedEventArgs e)
    {
        e.Handled = true;
        if (IsHttps(e.Uri)) _web.CoreWebView2.Navigate(e.Uri);
    }

    private async void OnNavigationCompleted(object? sender, CoreWebView2NavigationCompletedEventArgs e)
    {
        if (!Uri.TryCreate(_web.CoreWebView2.Source, UriKind.Absolute, out var uri)) return;
        if (uri.Scheme != Uri.UriSchemeHttps || !string.Equals(uri.Host, "music.youtube.com", StringComparison.OrdinalIgnoreCase)) return;
        var cookies = await _web.CoreWebView2.CookieManager.GetCookiesAsync("https://music.youtube.com/");
        var pairs = new List<string>();
        bool hasSapisid = false;
        var now = DateTimeOffset.UtcNow;
        foreach (var c in cookies)
        {
            if (c.Expires != DateTime.MinValue && c.Expires < now.UtcDateTime) continue;
            if (c.Name.IndexOfAny(['\r', '\n', ';', '=']) >= 0 || c.Value.IndexOfAny(['\r', '\n', ';']) >= 0) continue;
            pairs.Add($"{c.Name}={c.Value}");
            if (c.Name == "SAPISID" || c.Name == "__Secure-3PAPISID") hasSapisid = true;
        }
        if (!hasSapisid) return;
        if (Program.SaveSessionDpapi(string.Join("; ", pairs)))
        {
            SignedIn = true;
            try { await _web.CoreWebView2.Profile.ClearBrowsingDataAsync(); } catch { }
            Close();
        }
    }

    private void CleanupProfile()
    {
        try { _web.Dispose(); } catch { }
        if (_browserPid != 0)
        {
            try
            {
                using var proc = Process.GetProcessById((int)_browserPid);
                proc.WaitForExit(3000);
            }
            catch { }
        }
        for (int attempt = 0; attempt < 15 && Directory.Exists(_profileDir); attempt++)
        {
            try
            {
                Directory.Delete(_profileDir, recursive: true);
                break;
            }
            catch
            {
                Thread.Sleep(150);
            }
        }
    }
}
