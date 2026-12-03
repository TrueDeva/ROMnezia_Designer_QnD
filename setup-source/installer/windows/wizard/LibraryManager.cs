using System.Diagnostics;
using System.Text.Json;

namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    internal sealed class LibraryManager : SetupUtilityDialog
    {
        private sealed record Library(string Path, string Name, string Banks, string Details, bool Present, bool Active)
        {
            internal string State => Present ? (Active ? "Active" : "Previous") : (Active ? "Active · Missing" : "Missing");
        }

        private readonly Func<string[], Task<JsonElement>> run;
        private readonly ListView libraries = new()
        {
            Dock = DockStyle.Fill, View = View.Details, FullRowSelect = true, MultiSelect = false,
            HideSelection = false, HeaderStyle = ColumnHeaderStyle.Nonclickable, AccessibleName = "Prepared sound libraries"
        };
        private readonly TextBox details = new()
        {
            ReadOnly = true, Multiline = true, Dock = DockStyle.Fill, ScrollBars = ScrollBars.Vertical,
            AccessibleName = "Selected library folder and details"
        };
        private readonly Label status = new() { AutoSize = true, Dock = DockStyle.Top, Margin = new Padding(0, 3, 0, 6) };
        private readonly Button primary = DialogAction("Use this library");
        private readonly Button verify = DialogAction("Verify");
        private readonly Button locate = DialogAction("Locate…");
        private readonly Button browse = DialogAction("Use existing library…");
        private readonly Button open = DialogAction("Open folder");
        private readonly Button close = DialogAction("Close");
        private bool busy;
        private Library? Selected => libraries.SelectedItems.Count == 0 ? null : libraries.SelectedItems[0].Tag as Library;

        internal event Action? ReadyForCapture;

        internal LibraryManager(Func<string[], Task<JsonElement>> run, bool highContrast = false, float previewScale = 0,
                                bool compact = false)
            : base("ROMnézia QnD · Library Manager", compact ? new Size(560, 420) : new Size(730, 465), highContrast, previewScale)
        {
            this.run = run;
            var layout = new TableLayoutPanel
            {
                Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 6, Padding = new Padding(16, 12, 16, 12)
            };
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 62));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 38));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            var header = Page(2);
            header.Dock = DockStyle.Fill;
            header.ColumnStyles[0] = new ColumnStyle(SizeType.Percent, 100);
            header.ColumnStyles[1] = new ColumnStyle(SizeType.AutoSize);
            header.Margin = new Padding(0, 0, 0, 6);
            header.Controls.Add(Heading("Sound libraries"), 0, 0);
            header.Controls.Add(browse, 1, 0);
            layout.Controls.Add(header, 0, 0);
            libraries.Columns.Add("State");
            libraries.Columns.Add("Library");
            ResizeColumns(libraries, previewScale);
            layout.Controls.Add(libraries, 0, 1);
            layout.Controls.Add(new Label { Text = "Library folder and details", AutoSize = true, Margin = new Padding(3, 8, 3, 2) }, 0, 2);
            layout.Controls.Add(details, 0, 3);
            layout.Controls.Add(status, 0, 4);

            var footer = Page(2);
            footer.Dock = DockStyle.Fill;
            footer.AutoSizeMode = AutoSizeMode.GrowAndShrink;
            footer.RowCount = 1;
            footer.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            footer.ColumnStyles[0] = new ColumnStyle(SizeType.Percent, 100);
            footer.ColumnStyles[1] = new ColumnStyle(SizeType.AutoSize);
            var actions = Buttons(primary, verify, open, locate);
            actions.AutoSizeMode = AutoSizeMode.GrowAndShrink;
            actions.WrapContents = false;
            footer.Controls.Add(actions, 0, 0);
            footer.Controls.Add(close, 1, 0);
            layout.Controls.Add(footer, 0, 5);
            Controls.Add(layout);

            close.DialogResult = DialogResult.Cancel;
            CancelButton = close;
            FormClosing += (_, args) => args.Cancel = busy;
            Shown += async (_, _) =>
            {
                await Work(async () => await RefreshList());
                ReadyForCapture?.Invoke();
            };
            libraries.SelectedIndexChanged += (_, _) => UpdateSelection();
            primary.Click += async (_, _) =>
            {
                if (Selected is { Present: false } missing) await LocateLibrary(missing);
                else if (Selected is { Present: true } row) await RunOperation(row.Active ? "verify" : "restore", row.Path);
            };
            verify.Click += async (_, _) => { if (Selected is { Present: true } row) await RunOperation("verify", row.Path); };
            locate.Click += async (_, _) => { if (Selected is { } row) await LocateLibrary(row); };
            browse.Click += async (_, _) =>
            {
                if (ChoosePackage(this, Selected?.Path) is { } folder) await RunOperation("restore", folder);
            };
            open.Click += (_, _) =>
            {
                if (Selected is not { Present: true } row) return;
                try { Process.Start(new ProcessStartInfo(row.Path) { UseShellExecute = true }); }
                catch (Exception error) { status.Text = error.Message; }
            };
            UpdateSelection();
        }

        protected override void OnLoad(EventArgs e)
        {
            base.OnLoad(e);
            UpdateSelection();
        }

        protected override void OnSystemColorsChanged(EventArgs e)
        {
            base.OnSystemColorsChanged(e);
            UpdateSelection();
        }

        private void UpdateSelection()
        {
            var row = Selected;
            details.Text = row is null ? "" : string.Join(Environment.NewLine, row.Path, row.Banks, row.Details).TrimEnd();
            primary.Visible = row is not null;
            primary.Text = row switch
            {
                { Present: false } => "Locate library…",
                { Active: true } => "Verify library",
                _ => "Use this library"
            };
            verify.Visible = row is { Present: true, Active: false };
            open.Visible = locate.Visible = row is { Present: true };
            libraries.Enabled = primary.Enabled = verify.Enabled = open.Enabled = locate.Enabled = browse.Enabled = close.Enabled = !busy;
            StyleAction(primary, !busy && row is not null);
            StyleAction(browse, !busy && row is null);
        }

        private async Task LocateLibrary(Library row)
        {
            if (ChoosePackage(this, row.Path) is { } folder) await RunOperation("relink", row.Path, folder);
        }

        internal static string? ChoosePackage(IWin32Window owner, string? initialFolder)
        {
            using var dialog = new OpenFileDialog
            {
                Title = "Open library-receipt.json inside your prepared sound library",
                Filter = "ROMnézia prepared library|library-receipt.json",
                InitialDirectory = initialFolder is not null && Directory.Exists(initialFolder)
                    ? initialFolder : Path.GetDirectoryName(initialFolder) ?? ""
            };
            if (dialog.ShowDialog(owner) != DialogResult.OK) return null;
            if (Path.GetFileName(dialog.FileName).Equals("library-receipt.json", StringComparison.OrdinalIgnoreCase))
                return Path.GetDirectoryName(dialog.FileName);
            MessageBox.Show(owner, "Open the library-receipt.json file inside a prepared library.",
                "ROMnézia QnD Library", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return null;
        }

        private static string Field(JsonElement item, string name) =>
            item.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String ? value.GetString()! : "";

        private async Task RefreshList(string? preferred = null)
        {
            var report = await run(["list"]);
            libraries.BeginUpdate();
            try
            {
                libraries.Items.Clear();
                ListViewItem? selected = null;
                foreach (var item in report.GetProperty("libraries").EnumerateArray())
                {
                    var path = Field(item, "path");
                    var name = Field(item, "name");
                    var banks = item.TryGetProperty("banks", out var list)
                        ? list.EnumerateArray().Select(bank => bank.GetString()).ToArray() : [];
                    var mode = Field(item, "mode") switch
                    {
                        "approximation" => "Approximation",
                        "residual" => "Residual",
                        _ => ""
                    };
                    var fit = Field(item, "fit");
                    var facts = new List<string>();
                    if (item.TryGetProperty("sounds", out var sounds)) facts.Add($"{sounds.GetInt32():N0} sounds");
                    if (fit.Length > 0) facts.Add($"Fit {fit}");
                    if (item.TryGetProperty("date", out var date))
                        facts.Add(DateTimeOffset.FromUnixTimeSeconds(date.GetInt64()).LocalDateTime.ToString("d"));
                    var title = FriendlyName(name, mode, banks.Length, facts);
                    var row = new Library(path, title, string.Join(", ", banks), string.Join(" · ", facts),
                        item.GetProperty("present").GetBoolean(), item.GetProperty("active").GetBoolean());
                    var entry = new ListViewItem([row.State, row.Name]) { Tag = row };
                    libraries.Items.Add(entry);
                    if (preferred is not null && row.Path.Equals(preferred, StringComparison.OrdinalIgnoreCase))
                        selected = entry;
                }
                if (selected is null && libraries.Items.Count > 0) selected = libraries.Items[0];
                if (selected is not null)
                {
                    selected.Selected = selected.Focused = true;
                    selected.EnsureVisible();
                }
            }
            finally { libraries.EndUpdate(); }
            status.Text = libraries.Items.Count == 0 ? "Use an existing library to select sounds you already prepared." : "";
        }

        private static string FriendlyName(string name, string mode, int banks, List<string> facts)
        {
            if (name.Length > 0 && !name.StartsWith("GM98-", StringComparison.OrdinalIgnoreCase)) return name;
            var title = mode.Length == 0 ? "Sound library" : mode;
            if (name.Contains("-AudioWarhol-", StringComparison.OrdinalIgnoreCase)) title = $"Audio-Warhol · {title}";
            if (banks > 0) title += $" · {banks} {(banks == 1 ? "bank" : "banks")}";
            if (facts.Count > 0) title += " · " + facts[^1];
            return title;
        }

        private async Task Work(Func<Task> work)
        {
            busy = true;
            status.Text = "Checking the library…";
            UpdateSelection();
            try { await work(); }
            catch (Exception error) { status.Text = error.Message; }
            finally { busy = false; UpdateSelection(); }
        }

        private Task RunOperation(string operation, string path, string? replacement = null) => Work(async () =>
        {
            var arguments = new List<string> { operation, "--package", path };
            if (replacement is not null) arguments.AddRange(["--replacement", replacement]);
            var result = await run(arguments.ToArray());
            await RefreshList(Field(result.GetProperty("library"), "path"));
            status.Text = operation == "verify" ? "Library verified."
                : result.GetProperty("selected").GetBoolean() ? "Library selected. Reopen QnD to load it."
                : "The previous library was relinked.";
        });
    }

    private static void ResizeColumns(ListView list, float previewScale)
    {
        void Fit()
        {
            var scale = previewScale > 0 ? previewScale : list.DeviceDpi / 96f;
            var state = (int)Math.Round(112 * scale);
            var scroll = SystemInformation.VerticalScrollBarWidth;
            list.Columns[0].Width = state;
            list.Columns[1].Width = Math.Max(1, list.ClientSize.Width - state - scroll);
        }
        list.ClientSizeChanged += (_, _) => Fit();
        Fit();
    }
}
