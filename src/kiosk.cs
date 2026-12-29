// KioskProject: one window, three claude.ai panes. Each pane keeps its own cookies.
// Build: mcs -target:winexe -platform:x64, referencing System.Windows.Forms, System.Drawing and the
// Microsoft.Web.WebView2 Core and WinForms DLLs; embed both DLLs and WebView2Loader.dll with -resource:file,file
using System;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

static class Program
{
    static readonly string Root = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "KioskProject");

    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindow(string cls, string title);

    static byte[] Resource(string name)
    {
        using (var s = Assembly.GetExecutingAssembly().GetManifestResourceStream(name))
        using (var m = new MemoryStream()) { s.CopyTo(m); return m.ToArray(); }
    }

    [STAThread]
    static void Main()
    {
        bool first;
        using (var mutex = new Mutex(true, "Local\\KioskProjectApp", out first))
        {
            if (!first)
            {
                IntPtr w = FindWindow(null, "KioskProject");
                if (w != IntPtr.Zero) { ShowWindow(w, 3); SetForegroundWindow(w); }
                return;
            }
            SetProcessDPIAware();
            AppDomain.CurrentDomain.AssemblyResolve += (o, e) =>
            {
                string n = new AssemblyName(e.Name).Name;
                return n.StartsWith("Microsoft.Web.WebView2.") ? Assembly.Load(Resource(n + ".dll")) : null;
            };
            Application.EnableVisualStyles();
            try { Run(); }
            catch (Exception ex) { MessageBox.Show(ex.Message, "KioskProject"); }
        }
    }

    static void Run()
    {
        string bin = Path.Combine(Root, "bin");
        Directory.CreateDirectory(bin);
        string loader = Path.Combine(bin, "WebView2Loader.dll");
        if (!File.Exists(loader)) File.WriteAllBytes(loader, Resource("WebView2Loader.dll"));
        CoreWebView2Environment.SetLoaderDllFolderPath(bin);
        CoreWebView2Environment.GetAvailableBrowserVersionString(); // throws if runtime is missing
        Application.Run(Window.Create(Root));
    }
}

static class Window
{
    public static Form Create(string root)
    {
        var form = new Form { Text = "KioskProject", WindowState = FormWindowState.Maximized,
                              ClientSize = new Size(1500, 900) };
        var grid = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 3, RowCount = 1 };
        grid.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        for (int i = 0; i < 3; i++)
        {
            grid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f / 3));
            var view = new WebView2
            {
                Dock = DockStyle.Fill,
                CreationProperties = new CoreWebView2CreationProperties
                    { UserDataFolder = Path.Combine(root, "accounts", (i + 1).ToString()) },
                Source = new Uri("https://claude.ai/")
            };
            view.CoreWebView2InitializationCompleted += (o, e) =>
            {
                if (!e.IsSuccess) MessageBox.Show(e.InitializationException.Message, "KioskProject");
            };
            grid.Controls.Add(view, i, 0);
        }
        form.Controls.Add(grid);
        return form;
    }
}
