using System;
using System.IO;
using System.Reflection;
using System.Threading.Tasks;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Platform.Storage;
using Avalonia.Themes.Fluent;
using USBCartPatcher;

namespace USBCartLinux {
static class Program {
    [STAThread] public static int Main(string[] args) {
        if (args.Length == 2 && args[0] == "--verify-source") {
            byte[] source = Core.ReadDump(args[1]);
            for (int i = 0; i < Core.FirmwareLabels.Length; i++) {
                var candidate = Core.BundledPatch(i);
                if (Core.Hex(Core.Hash(source)) == Core.Hex(candidate.SourceHash)) {
                    Console.WriteLine(Core.Hex(Core.Hash(Core.Apply(source, candidate)))); return 0;
                }
            }
            throw new InvalidDataException("No bundled firmware matches this dump.");
        }
        AppBuilder.Configure<App>().UsePlatformDetect().StartWithClassicDesktopLifetime(args); return 0;
    }
}
sealed class App : Application {
    public override void Initialize() { Styles.Add(new FluentTheme()); }
    public override void OnFrameworkInitializationCompleted() {
        if (ApplicationLifetime is IClassicDesktopStyleApplicationLifetime desktop) desktop.MainWindow = new PatcherWindow();
        base.OnFrameworkInitializationCompleted();
    }
}
sealed class PatcherWindow : Window {
    readonly TextBox input = new TextBox { Watermark = "Select your original FS dump..." };
    readonly TextBox log = new TextBox { IsReadOnly = true, AcceptsReturn = true, TextWrapping = TextWrapping.Wrap, MinHeight = 90 };
    readonly Button browse = new Button { Content = "Browse..." }, scan = new Button { Content = "Rescan" }, generate = new Button { Content = "Generate", HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Center };
    readonly ComboBox format = new ComboBox { ItemsSource = new[] { "FS KIP only (fs.kip)", "Complete SD release (.zip)" }, SelectedIndex = 0, HorizontalAlignment = HorizontalAlignment.Stretch };
    readonly ComboBox firmware = new ComboBox { ItemsSource = new[] { "Firmware: 23.5.0 exFAT", "Firmware: 23.6.0 exFAT" }, SelectedIndex = 1, HorizontalAlignment = HorizontalAlignment.Stretch };
    readonly TextBlock supported = new TextBlock();
    Core.Patch patch;
    readonly string home;
    public PatcherWindow() {
        Title = "USB Cart Mounter | FS Patcher"; Width = 880; Height = 780; MinWidth = 780; MinHeight = 680;
        home = Path.GetDirectoryName(Environment.GetEnvironmentVariable("APPIMAGE") ?? Environment.ProcessPath) ?? AppContext.BaseDirectory;
        patch = Core.BundledPatch(firmware.SelectedIndex);
        var body = new StackPanel { Margin = new Thickness(24), Spacing = 12 };
        body.Children.Add(new TextBlock { Text = "Generate your FS KIP", FontSize = 26, FontWeight = FontWeight.Bold });
        supported.Text = "Selected FS: " + patch.Label + "\nA matching dump is required. No FS KIP is bundled.";
        body.Children.Add(supported);
        body.Children.Add(new TextBlock { Text = "How to dump your FS with hekate", FontWeight = FontWeight.Bold });
        body.Children.Add(new TextBox { IsReadOnly = true, AcceptsReturn = true, TextWrapping = TextWrapping.Wrap, Height = 220, Text =
            "1. Boot hekate with the SD inserted.\n2. Open Tools, then the bottom tab ending in Pkg1/2.\n" +
            "3. Tap Dump Package1/2 and wait for successful extraction.\n4. Power off and connect the SD to your PC. Select ONE file:\n\n" +
            "SD:/backup/<console-id>/pkg/main/pkg2/ini/FS_exfat.kip1\nSD:/backup/<console-id>/pkg/main/pkg2/ini1.bin\n" +
            "Older hekate: SD:/backup/<console-id>/pkg2/ini1.bin\n\n" +
            "<console-id> is your backup ID folder; SD: means the mounted SD card. Use the main dump.\n" +
            "The tool dumps system eMMC; its firmware must match the supported FS above.\n\nBoot using the included USB Cart Mounter hekate 6.5.5 compatibility payload. Keep the official emuMMC module." });
        body.Children.Add(new TextBlock { Text = "Your original FS dump (.kip, .kip1, .kips or ini1.bin)" });
        var row = new Grid { ColumnDefinitions = new ColumnDefinitions("*,Auto,Auto"), ColumnSpacing = 8 };
        row.Children.Add(input); Grid.SetColumn(browse, 1); row.Children.Add(browse); Grid.SetColumn(scan, 2); row.Children.Add(scan);
        body.Children.Add(row); body.Children.Add(firmware); body.Children.Add(format); body.Children.Add(generate); body.Children.Add(log);
        body.Children.Add(new TextBlock { Text = "Runs locally. Keep your dump and generated KIP private.", Foreground = Brushes.Gray });
        Content = new ScrollViewer { Content = body };
        browse.Click += async delegate {
            var files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions { Title = "Select your original FS dump", AllowMultiple = false,
                FileTypeFilter = new[] { new FilePickerFileType("FS dump") { Patterns = new[] { "*.kip", "*.kip1", "*.kips", "*.bin" } }, FilePickerFileTypes.All } });
            if (files.Count > 0) input.Text = files[0].TryGetLocalPath();
        };
        firmware.SelectionChanged += delegate {
            patch = Core.BundledPatch(firmware.SelectedIndex);
            supported.Text = "Selected FS: " + patch.Label + "\nA matching dump is required. No FS KIP is bundled.";
            log.Text = "Select a matching original " + patch.Label + " dump, then click Generate.";
        };
        scan.Click += async delegate { await Scan(); }; generate.Click += async delegate { await Generate(); };
        Opened += async delegate { await Scan(); };
    }
    void Busy(bool value) { firmware.IsEnabled = input.IsEnabled = browse.IsEnabled = scan.IsEnabled = generate.IsEnabled = format.IsEnabled = !value; }
    async Task Scan() {
        Busy(true); log.Text = "Looking for matching .kip, .kip1 and .kips dumps beside the AppImage...";
        try {
            var matches = await Task.Run(() => Core.FindMatchingDumps(home, patch));
            if (matches.Count > 0) { input.Text = matches[0]; log.Text = "Found a matching dump: " + Path.GetFileName(matches[0]) + "\nChoose an output format and click Generate."; }
            else log.Text = "No matching dump found beside the AppImage. Use Browse, or add your dump and click Rescan.";
        } catch (Exception ex) { log.Text = "Could not scan: " + ex.Message + "\nUse Browse to select your dump."; }
        finally { Busy(false); }
    }
    async Task Generate() {
        Busy(true);
        try {
            if (string.IsNullOrWhiteSpace(input.Text) || !File.Exists(input.Text)) throw new IOException("Choose an existing original FS dump with Browse.");
            string sourcePath = Path.GetFullPath(input.Text), sd = Path.Combine(home, "SD-Files"); bool zip = format.SelectedIndex == 1;
            log.Text = "Checking your dump...";
            byte[] source = await Task.Run(() => Core.ReadDump(sourcePath)); Core.Validate(source, patch);
            if (zip) Core.SdFiles(sd);
            var file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions { Title = "Save generated " + (zip ? "SD release" : "FS KIP"),
                SuggestedFileName = zip ? "USBCartMounter-personal.zip" : "fs.kip", DefaultExtension = zip ? "zip" : "kip", ShowOverwritePrompt = true });
            if (file == null) { log.Text = "Cancelled. No output saved."; return; }
            string destination = file.TryGetLocalPath();
            if (destination == null) throw new IOException("Choose a local save location.");
            if (Path.GetFullPath(destination) == sourcePath || Path.GetFullPath(destination) == Environment.GetEnvironmentVariable("APPIMAGE")) throw new IOException("Choose a path separate from your dump and the AppImage.");
            log.Text = "Applying patch and checking the output SHA-256...";
            await Task.Run(() => Core.WriteOutput(destination, Core.Apply(source, patch), sd, zip));
            log.Text = "Success! Saved to:\n" + destination + "\nFS SHA-256: " + Core.Hex(patch.TargetHash) +
                (zip ? "\nExtract your personal ZIP to the SD root." : "\nCopy to SD:/" + Core.KipEntry) + "\nKeep this generated file private.";
        } catch (Exception ex) { log.Text = "Could not generate output:\n" + ex.Message; }
        finally { Busy(false); }
    }
}
}
