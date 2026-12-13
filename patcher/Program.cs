using System;
using System.Drawing;
using System.IO;
using System.Reflection;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace USBCartPatcher {
public sealed class PatcherForm : Form {
    readonly TextBox input = new TextBox(), log = new TextBox();
    readonly Button browse = new Button(), generate = new Button(), scan = new Button();
    readonly ComboBox format = new ComboBox(), firmware = new ComboBox();
    readonly Label supported = new Label();
    Core.Patch patch;
    public PatcherForm() {
        Text = "USB Cart Mounter | FS Patcher"; ClientSize = new Size(840, 760);
        MinimumSize = new Size(800, 770); Font = new Font("Segoe UI", 10);
        StartPosition = FormStartPosition.CenterScreen; BackColor = Color.FromArgb(245, 247, 250);
        var layout = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(26), ColumnCount = 2, RowCount = 10 };
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100)); layout.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 112));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 42)); layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 55));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 240));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 29)); layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 40));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 40)); layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 40)); layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 45));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100)); layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 30));
        var title = new Label { Text = "Generate your FS KIP", Font = new Font("Segoe UI", 20, FontStyle.Bold), Dock = DockStyle.Fill };
        layout.Controls.Add(title, 0, 0); layout.SetColumnSpan(title, 2);
        supported.Dock = DockStyle.Fill; layout.Controls.Add(supported, 0, 1); layout.SetColumnSpan(supported, 2);
        var help = new GroupBox { Text = "How to dump your FS with hekate", Dock = DockStyle.Fill, Padding = new Padding(12, 8, 12, 8) };
        var instructions = new TextBox { Multiline = true, ReadOnly = true, TabStop = false, Dock = DockStyle.Fill,
            ScrollBars = ScrollBars.Vertical, BorderStyle = BorderStyle.None, BackColor = Color.White,
            Font = new Font("Segoe UI", 9), Text =
            "1. Boot hekate with your SD card inserted.\r\n" +
            "2. Open Tools, then the bottom tab ending in Pkg1/2 (Arch bit / RCM / Touch / Pkg1/2).\r\n" +
            "3. Tap Dump Package1/2. Wait for extraction to finish successfully.\r\n" +
            "4. Power off, put the SD in your PC, then Browse to ONE of these files:\r\n\r\n" +
            "Preferred: SD:/backup/<console-id>/pkg/main/pkg2/ini/FS_exfat.kip1\r\n" +
            "Alternative: SD:/backup/<console-id>/pkg/main/pkg2/ini1.bin\r\n" +
            "Older hekate: SD:/backup/<console-id>/pkg2/ini1.bin (FS.kip1 may be in pkg2/ini/)\r\n\r\n" +
            "<console-id> is your backup folder's ID; SD: means your SD card's drive letter.\r\n" +
            "Use the main dump. Newer hekate names the exFAT FS file FS_exfat.kip1.\r\n" +
            "This tool dumps system eMMC; its firmware must match the FS supported above.\r\n" +
            "You only need one matching file. The patcher checks it before generating anything.\r\n\r\nBoot using the included USB Cart Mounter hekate 6.5.5 compatibility payload. Keep the official emuMMC module." };
        help.Controls.Add(instructions); layout.Controls.Add(help, 0, 2); layout.SetColumnSpan(help, 2);
        var label = new Label { Text = "Your original FS dump (.kip, .kip1 or ini1.bin)", Dock = DockStyle.Fill };
        layout.Controls.Add(label, 0, 3);
        scan.Text = "Rescan"; scan.Dock = DockStyle.Fill;
        scan.Click += async delegate { await ScanBesideExe(); };
        layout.Controls.Add(scan, 1, 3);
        input.Dock = DockStyle.Fill; input.AllowDrop = true;
        input.DragEnter += delegate(object sender, DragEventArgs e) { if (e.Data.GetDataPresent(DataFormats.FileDrop)) e.Effect = DragDropEffects.Copy; };
        input.DragDrop += delegate(object sender, DragEventArgs e) { var files = (string[])e.Data.GetData(DataFormats.FileDrop); if (files.Length == 1) input.Text = files[0]; };
        browse.Text = "Browse..."; browse.Dock = DockStyle.Fill;
        browse.Click += delegate { using (var dialog = new OpenFileDialog { Filter = "FS dump|*.kip;*.kip1;*.kips;*.bin|All files|*.*", Title = "Select your own original FS dump" }) if (dialog.ShowDialog(this) == DialogResult.OK) input.Text = dialog.FileName; };
        layout.Controls.Add(input, 0, 4); layout.Controls.Add(browse, 1, 4);
        firmware.DropDownStyle = ComboBoxStyle.DropDownList; firmware.Dock = DockStyle.Fill;
        firmware.Items.AddRange(new object[] { "Firmware: 23.5.0 exFAT", "Firmware: 23.6.0 exFAT" });
        layout.Controls.Add(firmware, 0, 5); layout.SetColumnSpan(firmware, 2);
        format.DropDownStyle = ComboBoxStyle.DropDownList; format.Dock = DockStyle.Fill;
        format.Items.AddRange(new object[] { "FS KIP only (fs.kip)", "Complete SD release (.zip)" }); format.SelectedIndex = 0;
        layout.Controls.Add(format, 0, 6); layout.SetColumnSpan(format, 2);
        generate.Text = "Generate"; generate.Dock = DockStyle.Fill; generate.BackColor = Color.FromArgb(24, 100, 180); generate.ForeColor = Color.White;
        generate.FlatStyle = FlatStyle.Flat; generate.Click += async delegate { await Generate(); };
        layout.Controls.Add(generate, 0, 7); layout.SetColumnSpan(generate, 2);
        log.Multiline = true; log.ReadOnly = true; log.ScrollBars = ScrollBars.Vertical; log.Dock = DockStyle.Fill;
        log.BackColor = Color.White; layout.Controls.Add(log, 0, 8); layout.SetColumnSpan(log, 2);
        var footer = new Label { Text = "Runs locally. Keep your dump and generated KIP private.", Dock = DockStyle.Fill, ForeColor = Color.DimGray };
        layout.Controls.Add(footer, 0, 9); layout.SetColumnSpan(footer, 2); Controls.Add(layout);
        try {
            firmware.SelectedIndexChanged += delegate {
                patch = Core.BundledPatch(firmware.SelectedIndex);
                supported.Text = "Selected FS: " + patch.Label + "\nA matching dump is required. No FS KIP is bundled.";
                log.Text = "Select a matching original " + patch.Label + " dump, then click Generate.";
            };
            firmware.SelectedIndex = 1;
            supported.Text = "Supported FS: " + patch.Label + "\nA matching dump is required. No FS KIP is bundled.";
            log.Text = "Select your FS dump, choose an output format, then click Generate.";
        } catch (Exception ex) { log.Text = "Cannot load release patch: " + ex.Message; generate.Enabled = scan.Enabled = false; }
        Shown += async delegate { if (patch != null) await ScanBesideExe(); };
    }
    async Task ScanBesideExe() {
        firmware.Enabled = scan.Enabled = generate.Enabled = browse.Enabled = input.Enabled = false;
        log.Text = "Looking for a matching .kip, .kip1 or .kips dump beside the EXE...";
        try {
            var matches = await Task.Run(() => Core.FindMatchingDumps(AppDomain.CurrentDomain.BaseDirectory, patch));
            if (matches.Count > 0) {
                input.Text = matches[0];
                log.Text = "Found a matching FS dump beside the EXE:\r\n" + Path.GetFileName(matches[0]) +
                    "\r\nChoose an output format and click Generate.";
                if (matches.Count > 1) log.AppendText("\r\n" + matches.Count + " matching dumps found; selected the first by filename. Browse can select another.");
            } else log.Text = "No matching .kip, .kip1 or .kips dump found beside the EXE.\r\nUse Browse, or add your original dump beside the EXE and click Rescan.";
        } catch (Exception ex) { log.Text = "Could not scan beside the EXE: " + ex.Message + "\r\nUse Browse to select your dump."; }
        finally { firmware.Enabled = scan.Enabled = generate.Enabled = browse.Enabled = input.Enabled = true; }
    }
    async Task Generate() {
        firmware.Enabled = generate.Enabled = browse.Enabled = input.Enabled = format.Enabled = scan.Enabled = false;
        try {
            if (string.IsNullOrWhiteSpace(input.Text)) throw new IOException("Choose your original FS dump with Browse, or drag it into the file box.");
            string sourcePath = Path.GetFullPath(input.Text.Trim()); bool zip = format.SelectedIndex == 1;
            if (!File.Exists(sourcePath)) throw new FileNotFoundException("That dump file could not be found. Use Browse to select an existing file.");
            string sd = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "SD-Files");
            log.Text = "Checking your dump...";
            byte[] source = await Task.Run(() => Core.ReadDump(sourcePath));
            Core.Validate(source, patch);
            if (zip) Core.SdFiles(sd);
            using (var save = new SaveFileDialog { Title = "Save generated " + (zip ? "SD release" : "FS KIP"),
                Filter = zip ? "ZIP archive|*.zip" : "FS KIP|*.kip", FileName = zip ? "USBCartMounter-personal.zip" : "fs.kip", OverwritePrompt = true }) {
                if (save.ShowDialog(this) != DialogResult.OK) { log.Text = "Cancelled. No output saved."; return; }
                string destination = Path.GetFullPath(save.FileName);
                if (string.Equals(destination, sourcePath, StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(destination, sd, StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(destination, Application.ExecutablePath, StringComparison.OrdinalIgnoreCase))
                    throw new IOException("Choose an output path separate from the dump and patcher files.");
                log.Text = "Dump matched. Applying patch and verifying the release SHA-256...";
                await Task.Run(() => Core.WriteOutput(destination, Core.Apply(source, patch), sd, zip));
                log.Text = "Success! Saved to:\r\n" + destination + "\r\n\r\nFS SHA-256: " + Core.Hex(patch.TargetHash) +
                    (zip ? "\r\nExtract your personal ZIP to the SD card root." : "\r\nCopy to SD:/" + Core.KipEntry) + "\r\nKeep this generated file private.";
            }
        } catch (Exception ex) { log.Text = "Could not generate output:\r\n" + ex.Message; }
        finally { firmware.Enabled = generate.Enabled = browse.Enabled = input.Enabled = format.Enabled = scan.Enabled = true; }
    }
}
static class Program {
    [STAThread] static void Main() {
        Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false); Application.Run(new PatcherForm());
    }
}
}
