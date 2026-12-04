using System.Diagnostics;
using System.Text.Json;

namespace Romnezia.Setup;

internal sealed class LibraryManager : Form
{
    private sealed record Library(string Path, string Name, string Banks, string Details, bool Present, bool Active)
    {
        public override string ToString() => $"{(Active ? "Active" : "Previous")}{(Present ? "" : " · Missing")}  |  {Name}";
    }

    private readonly Func<string[], Task<JsonElement>> run;
    private readonly ListBox libraries = new() { Dock = DockStyle.Fill, IntegralHeight = false };
    private readonly TextBox details = new() { ReadOnly = true, Multiline = true, Dock = DockStyle.Fill, ScrollBars = ScrollBars.Vertical };
    private readonly Label status = new() { AutoSize = true, MaximumSize = new Size(710, 0) };
    private readonly Button verify = new() { Text = "Verify", AutoSize = true };
    private readonly Button restore = new() { Text = "Restore", AutoSize = true };
    private readonly Button locate = new() { Text = "Locate…", AutoSize = true };
    private readonly Button browse = new() { Text = "Use existing library…", AutoSize = true };
    private readonly Button open = new() { Text = "Open folder", AutoSize = true };
    private readonly Button close = new() { Text = "Close", AutoSize = true };
    private bool busy;
    private Library? Selected => libraries.SelectedItem as Library;

    internal LibraryManager(Func<string[], Task<JsonElement>> run)
    {
        this.run = run;
        Text = "ROMnézia QnD Library Manager";
        ClientSize = new Size(760, 455);
        MinimumSize = new Size(690, 420);
        StartPosition = FormStartPosition.CenterParent;
        AutoScaleMode = AutoScaleMode.Dpi;
        var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, Padding = new Padding(14) };
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 55));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 45));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.Controls.Add(new Label
        {
            Text = "To use a prepared library, choose its library-receipt.json file. Reopen your DAW after switching.",
            AutoSize = true, Margin = new Padding(3, 0, 3, 9)
        }, 0, 0);
        libraries.AccessibleName = "Prepared libraries";
        details.AccessibleName = "Selected library details";
        layout.Controls.Add(libraries, 0, 1);
        layout.Controls.Add(details, 0, 2);
        layout.Controls.Add(status, 0, 3);
        var actions = new FlowLayoutPanel { Dock = DockStyle.Fill, AutoSize = true, WrapContents = false };
        actions.Controls.AddRange([browse, restore, locate, verify, open, close]);
        layout.Controls.Add(actions, 0, 4);
        Controls.Add(layout);
        CancelButton = close;
        close.Click += (_, _) => Close();
        FormClosing += (_, args) => args.Cancel = busy;
        Shown += async (_, _) => await Work(async () => await RefreshList());
        libraries.SelectedIndexChanged += (_, _) => UpdateSelection();
        verify.Click += async (_, _) => { if (Selected is { } row) await RunOperation("verify", row.Path); };
        restore.Click += async (_, _) => { if (Selected is { } row) await RunOperation("restore", row.Path); };
        locate.Click += async (_, _) =>
        {
            if (Selected is { } row && ChoosePackage(row.Path) is { } folder)
                await RunOperation("relink", row.Path, folder);
        };
        browse.Click += async (_, _) =>
        {
            if (ChoosePackage(Selected?.Path) is { } folder) await RunOperation("restore", folder);
        };
        open.Click += (_, _) =>
        {
            if (Selected is not { Present: true } row) return;
            try { Process.Start(new ProcessStartInfo(row.Path) { UseShellExecute = true }); }
            catch (Exception error) { status.Text = error.Message; }
        };
        UpdateSelection();
    }

    private void UpdateSelection()
    {
        var row = Selected;
        details.Text = row is null ? "" : string.Join("\r\n", row.Path, row.Banks, row.Details);
        verify.Enabled = !busy && row is { Present: true };
        restore.Enabled = !busy && row is { Present: true, Active: false };
        locate.Enabled = !busy && row is not null;
        open.Enabled = !busy && row is { Present: true };
        browse.Enabled = close.Enabled = !busy;
    }

    private string? ChoosePackage(string? initialFolder) => ChoosePackage(this, initialFolder);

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
        libraries.Items.Clear();
        foreach (var item in report.GetProperty("libraries").EnumerateArray())
        {
            var banks = item.TryGetProperty("banks", out var list) ? string.Join(", ", list.EnumerateArray().Select(bank => bank.GetString())) : "";
            var facts = new List<string>();
            if (item.TryGetProperty("sounds", out var sounds)) facts.Add($"{sounds.GetInt32()} sounds");
            if (Field(item, "mode") is { Length: > 0 } mode) facts.Add($"{mode} / fit {Field(item, "fit")}");
            if (item.TryGetProperty("date", out var date))
                facts.Add(DateTimeOffset.FromUnixTimeSeconds(date.GetInt64()).LocalDateTime.ToString("d"));
            var row = new Library(Field(item, "path"), Field(item, "name"), banks, string.Join(" · ", facts),
                item.GetProperty("present").GetBoolean(), item.GetProperty("active").GetBoolean());
            libraries.Items.Add(row);
            if (preferred is not null && row.Path.Equals(preferred, StringComparison.OrdinalIgnoreCase))
                libraries.SelectedItem = row;
        }
        if (libraries.SelectedIndex < 0 && libraries.Items.Count > 0) libraries.SelectedIndex = 0;
        status.Text = libraries.Items.Count == 0 ? "Choose Use existing library to open one you already prepared." : "";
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
            : result.GetProperty("selected").GetBoolean() ? "Library selected. Reopen your DAW to load it."
            : "The previous library was relinked.";
    });
}
