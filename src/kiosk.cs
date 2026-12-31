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
    const int Max = 3;

    public static Form Create(string root)
    {
        // Borderless and maximized covers the whole screen, including the Windows taskbar.
        var form = new Form { Text = "KioskProject", FormBorderStyle = FormBorderStyle.None,
                              WindowState = FormWindowState.Maximized };
        var strip = new Panel { Dock = DockStyle.Fill };
        var scroll = new HScrollBar { Dock = DockStyle.Bottom };
        var bar = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, Padding = new Padding(4) };
        var close = new Button { Text = "\u2715", AutoSize = true };
        var minus = new Button { Text = "\u2212", AutoSize = true };
        var plus = new Button { Text = "+", AutoSize = true };
        var views = new System.Collections.Generic.List<WebView2>();

        Action place = () =>
        {
            int width = Math.Max(500, strip.Width * 2 / 5);
            for (int i = 0; i < views.Count; i++)
                views[i].SetBounds(i * width - scroll.Value, 0, width, strip.Height);
        };

        // Each pane takes two fifths of the screen, so part of the third shows that there is more.
        Action arrange = () =>
        {
            int width = Math.Max(500, strip.Width * 2 / 5);
            int page = Math.Max(1, strip.Width);
            int over = Math.Max(0, views.Count * width - page);
            scroll.Value = Math.Min(scroll.Value, over);
            scroll.Maximum = over + page - 1;
            scroll.LargeChange = page;
            scroll.SmallChange = 80;
            scroll.Enabled = over > 0;
            minus.Enabled = views.Count > 1;
            plus.Enabled = views.Count < Max;
            place();
        };

        Action add = () =>
        {
            var view = new WebView2
            {
                CreationProperties = new CoreWebView2CreationProperties
                    { UserDataFolder = Path.Combine(root, "accounts", (views.Count + 1).ToString()) },
                Source = new Uri("https://claude.ai/")
            };
            view.CoreWebView2InitializationCompleted += (o, e) =>
            {
                if (!e.IsSuccess && !view.IsDisposed)
                    MessageBox.Show(e.InitializationException.Message, "KioskProject");
            };
            views.Add(view);
            strip.Controls.Add(view);
            arrange();
        };

        plus.Click += (o, e) =>
        {
            if (views.Count >= Max) return;
            add();
            scroll.Value = Math.Max(0, scroll.Maximum - scroll.LargeChange + 1);
            place();
        };
        // Removes the rightmost pane. Its saved login stays for when it is added back.
        minus.Click += (o, e) =>
        {
            if (views.Count <= 1) return;
            var last = views[views.Count - 1];
            views.RemoveAt(views.Count - 1);
            strip.Controls.Remove(last);
            last.Dispose();
            arrange();
        };

        bar.Controls.Add(minus);
        bar.Controls.Add(plus);
        bar.Controls.Add(close);
        close.Click += (o, e) => form.Close();
        scroll.ValueChanged += (o, e) => place();
        form.Controls.Add(strip);
        form.Controls.Add(scroll);
        form.Controls.Add(bar);
        strip.Resize += (o, e) => arrange();
        form.Load += (o, e) => { for (int i = 0; i < Max; i++) add(); };
        return form;
    }
}
