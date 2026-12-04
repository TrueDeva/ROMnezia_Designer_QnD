using System.Diagnostics;
using System.Globalization;
using System.Media;
using System.Text;
using System.Text.Json;

namespace Romnezia.Setup;

internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        ApplicationConfiguration.Initialize();
        try
        {
            var options = new Dictionary<string, string>();
            for (var i = 0; i < args.Length; ++i)
            {
                var option = args[i];
                if (option == "--capture-only")
                {
                    options.Add(option, "true");
                    continue;
                }
                if (i + 1 >= args.Length)
                    throw new ArgumentException($"Provide a value for {option}.");
                var value = args[++i];
                options.Add(option, option switch
                {
                    "--preview-task" when value is "install" or "prepare" or "plugin-only" => value,
                    "--preview-method" when value is "approximation" or "residual" => value,
                    "--preview-synthesis" when value is "standard" or "audio-warhol" => value,
                    "--preview-scale" when value is "100" or "150" or "200" => value,
                    "--python" or "--msi" or "--source-folder" or "--rehearse" or "--preview"
                        or "--preview-library-folder" or "--installed-bundle" => Path.GetFullPath(value),
                    _ => throw new ArgumentException($"Invalid Setup option {option}.")
                });
            }
            using var wizard = new Wizard(options);
            Application.Run(wizard);
            return Environment.ExitCode;
        }
        catch (Exception error)
        {
            MessageBox.Show(error.Message, "ROMnézia QnD Setup", MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }
}

internal sealed class Wizard : Form
{
    private enum TaskKind { Install, Prepare, PluginOnly }
    private enum Step { Task, Sources, Method, Noise, Destination, Review, Working, Complete }
    private enum HoldInput { None, Mouse, Keyboard }
    private static readonly (string Key, string Name)[] Banks =
    [
        ("input", "General MIDI"), ("sc55", "55 Series"), ("mu10", "Experimental Oboe"),
        ("mt32", "LA Tones"), ("canvas", "Studio Bank and 88 Series"), ("virtual", "Virtual Bank")
    ];
    private static readonly string[] StepNames = ["Original files", "Sound method", "Starting noise", "Library location", "Review"];
    private static readonly string[] WarholStrengths = ["Light", "Medium", "Collapse"];
    private static readonly string[] AuditionNames = ["Standard", .. WarholStrengths];
    private const int NoiseHoldMilliseconds = 1000;
    private static readonly (string Code, string Title)[] ProgressStages =
    [
        ("check-inputs", "Check original sound files"), ("prepare-library", "Prepare samples"),
        ("verify-library", "Verify the library"), ("install-programs", "Install QnD"),
        ("select-library", "Select the library")
    ];
    private sealed class RunnerFailure(JsonElement result, string message) : Exception(message)
    {
        internal JsonElement Result { get; } = result;
    }

    private sealed class MethodChoice : RadioButton
    {
        private bool receivingFocus;

        protected override void OnEnter(EventArgs e)
        {
            receivingFocus = true;
            try { base.OnEnter(e); }
            finally { receivingFocus = false; }
        }

        protected override void OnClick(EventArgs e)
        {
            // WinForms sends Click to a radio button when it gains keyboard focus.
            if (!receivingFocus) base.OnClick(e);
        }
    }

    private readonly IReadOnlyDictionary<string, string> options;
    private readonly string package, python, runner, hostName, defaultDestination;
    private readonly string? preview, rehearsal, installedFixture;
    private readonly string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
    private readonly TableLayoutPanel[] pages = Enum.GetValues<Step>().Select(_ => Page()).ToArray();
    private readonly Panel content = new() { Dock = DockStyle.Fill };
    private readonly TableLayoutPanel guide = Page(StepNames.Length);
    private readonly Label[] stepLabels = StepNames.Select(LabelFor).ToArray();
    private readonly Label heading = LabelFor("");
    private readonly Label status = LabelFor("");
    private readonly Button back = ButtonFor("Back");
    private readonly Button next = ButtonFor("");
    private readonly Button cancel = ButtonFor("Cancel");

    private readonly Button install = ButtonFor("Install QnD and prepare sounds");
    private readonly Button prepare = ButtonFor("Prepare sounds only");
    private readonly Button other = ButtonFor("Other options…");
    private readonly Button pluginOnly = ButtonFor("Install programs only");
    private readonly Button existing = ButtonFor("Use a prepared library…");
    private readonly Button download = ButtonFor("Microsoft download");
    private readonly Button recheck = ButtonFor("Check again");
    private readonly Label requirementStatus = LabelFor("");
    private readonly TableLayoutPanel otherOptions = Page();
    private readonly FlowLayoutPanel runtimeActions;

    private readonly Button chooseSource = ButtonFor("Choose original files folder…");
    private readonly Button checkBeside = ButtonFor("Check beside Setup");
    private readonly Button rescan = ButtonFor("Scan again");
    private readonly Button files = ButtonFor("View required files");
    private readonly TextBox sourcePath = PathDisplay("Original sound files folder");
    private readonly Label sourceMessage = LabelFor("Choose a folder to check the files for all six sound banks.");
    private readonly Label[] bankStatus = Banks.Select(_ => LabelFor("Not checked")).ToArray();

    private readonly RadioButton standard = RadioFor("Standard");
    private readonly RadioButton audioWarhol = RadioFor("Audio-Warhol");
    private readonly CheckBox warholDetail = CheckFor("Detail");
    private readonly CheckBox warholInk = CheckFor("Missing Ink");
    private readonly CheckBox warholShortFit = CheckFor("Short Fit");
    private readonly ComboBox warholStrength = new()
    {
        DropDownStyle = ComboBoxStyle.DropDownList, Width = 150, AccessibleName = "Audio-Warhol strength"
    };
    private readonly FlowLayoutPanel warholTechniquesRow = Buttons();
    private readonly FlowLayoutPanel warholStrengthRow = Buttons();
    private readonly Label warholRequired = LabelFor("Choose at least one technique.");
    private readonly RadioButton approximate = RadioFor("Approximation (Default experience)");
    private readonly RadioButton residual = RadioFor("Residual (Experimental)");
    private readonly ComboBox fit = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 150, AccessibleName = "Fit" };
    private readonly Label fitHelp = LabelFor("A higher fit makes the approximation closer to the original.");

    private readonly Button generateNoise = ButtonFor("Hold to generate");
    private readonly Button auditionNoise = ButtonFor("Audition noise");
    private readonly Button auditionSynthesis = ButtonFor("Audition synthesis");
    private readonly TableLayoutPanel synthesisAuditions = Page();
    private readonly Label auditionChoice = LabelFor("");
    private readonly Label noiseStatus = LabelFor("");
    private readonly ProgressBar noiseProgress = new()
    {
        Dock = DockStyle.Top, Maximum = NoiseHoldMilliseconds, AccessibleName = "Hold progress"
    };
    private readonly System.Windows.Forms.Timer noiseTimer = new() { Interval = 20 };
    private readonly Stopwatch noiseHold = new();
    private HoldInput heldBy;
    private uint? seed;
    private MemoryStream? noiseWave;
    private SoundPlayer? noisePlayer;
    private Dictionary<string, byte[]>? synthesisClips;
    private MemoryStream? synthesisWave;
    private SoundPlayer? synthesisPlayer;

    private int WarholTechniques => (warholDetail.Checked ? 1 : 0) | (warholInk.Checked ? 2 : 0)
        | (warholShortFit.Checked ? 4 : 0);
    private string LibraryOutput => residual.Checked ? "residual" : "approximation";
    private string WarholStrength => WarholStrengths[warholStrength.SelectedIndex].ToLowerInvariant();

    private readonly TextBox destination = PathDisplay("Prepared library folder", wrap: true);
    private readonly TextBox workingFolder = PathDisplay("Working waveforms folder", wrap: true);
    private readonly CheckBox keepWorking = CheckFor("Keep working waveforms");
    private readonly CheckBox freshCopy = CheckFor("Prepare a fresh copy and keep earlier packages");
    private readonly Button advanced = ButtonFor("Advanced options…");
    private readonly TableLayoutPanel advancedOptions = Page();
    private readonly TableLayoutPanel workingPath;
    private readonly TableLayoutPanel review = Page(2);
    private readonly Label progress = LabelFor("");
    private readonly Label[] phaseLabels = ProgressStages.Select(_ => LabelFor("")).ToArray();
    private readonly Label outcome = LabelFor("");
    private readonly TextBox preparedPath = PathDisplay("Prepared library folder", wrap: true);
    private readonly Button open = ButtonFor("Open library folder");
    private readonly Button manager = ButtonFor("Library Manager…");
    private Font emphasis;
    private Font titleFont = new("Segoe UI", 15, FontStyle.Bold);

    private Step step;
    private TaskKind task;
    private bool busy, runtimeReady, completeSources, otherExpanded, advancedExpanded, destinationChosen;
    private string? retryLibrary;
    private JsonElement sourceReport;

    internal Wizard(IReadOnlyDictionary<string, string> options)
    {
        this.options = options;
        var support = Path.Combine(AppContext.BaseDirectory, "support");
        using var configuration = JsonDocument.Parse(File.ReadAllText(Path.Combine(support, "config", "version.json")));
        var version = configuration.RootElement.GetProperty("product_version").GetString()!;
        var stable = configuration.RootElement.GetProperty("release_status").GetString() == "stable";
        var displayVersion = stable && version.EndsWith(".0", StringComparison.Ordinal) ? version[..^2] : version;
        hostName = $"ROMnezia QnD {(stable ? 'V' : 'v')}{displayVersion}";
        package = options.GetValueOrDefault("--msi") ??
            Path.Combine(AppContext.BaseDirectory, $"ROMnezia-QnD-{version}-win64-local.msi");
        python = options.GetValueOrDefault("--python") ?? Path.Combine(AppContext.BaseDirectory, "runtime", "python.exe");
        runner = Path.Combine(support, "installer", "windows", "Setup-QnD.py");
        rehearsal = options.GetValueOrDefault("--rehearse");
        preview = options.GetValueOrDefault("--preview");
        installedFixture = options.GetValueOrDefault("--installed-bundle");
        if (options.Keys.Any(key => key.StartsWith("--preview", StringComparison.Ordinal) || key == "--capture-only")
            && (preview is null || rehearsal is null))
            throw new ArgumentException("Preview requires an isolated rehearsal folder.");
        if (installedFixture is not null && rehearsal is null)
            throw new ArgumentException("An installed-bundle fixture requires an isolated rehearsal folder.");
        var common = Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData);
        defaultDestination = options.GetValueOrDefault("--preview-library-folder") ??
            (rehearsal is null ? Path.Combine(common, "Gehenna2035", "ROMneziaQnD", "Assets") : Path.Combine(rehearsal, "library"));
        destination.Text = defaultDestination;
        workingFolder.Text = rehearsal is null
            ? Path.Combine(local, "Gehenna2035", "ROMneziaDesignerQnD", "Provenance") : Path.Combine(rehearsal, "provenance");

        Text = "ROMnézia QnD Setup";
        BackColor = SystemColors.Window;
        ForeColor = SystemColors.WindowText;
        Font = SystemFonts.MessageBoxFont;
        emphasis = new Font(Font, FontStyle.Bold);
        AutoScaleMode = AutoScaleMode.Dpi;
        AutoScaleDimensions = new SizeF(96, 96);
        ClientSize = new Size(700, 548);
        FormBorderStyle = FormBorderStyle.FixedDialog;
        StartPosition = FormStartPosition.CenterScreen;
        MinimizeBox = MaximizeBox = false;
        if (preview is not null) { ShowInTaskbar = false; Opacity = 0; }

        var root = Page();
        root.Dock = DockStyle.Fill;
        root.AutoSize = false;
        root.Padding = new Padding(18, 12, 18, 0);
        foreach (var style in new[] { SizeType.AutoSize, SizeType.AutoSize, SizeType.Percent, SizeType.AutoSize, SizeType.AutoSize })
            root.RowStyles.Add(new RowStyle(style, style == SizeType.Percent ? 100 : 0));
        root.Controls.Add(guide, 0, 0);
        for (var i = 0; i < stepLabels.Length; ++i)
        {
            stepLabels[i].AccessibleName = $"Step {i + 1}, {StepNames[i]}";
            guide.Controls.Add(stepLabels[i], i, 0);
        }
        heading.Font = titleFont;
        heading.Margin = new Padding(4, 8, 4, 12);
        root.Controls.Add(heading, 0, 1);
        root.Controls.Add(content, 0, 2);
        root.Controls.Add(status, 0, 3);
        var commands = Buttons(cancel, next, back);
        commands.FlowDirection = FlowDirection.RightToLeft;
        commands.Padding = new Padding(0, 5, 0, 6);
        commands.BackColor = SystemColors.Control;
        root.Controls.Add(commands, 0, 4);
        foreach (var page in pages)
        {
            var host = new Panel { Dock = DockStyle.Fill, AutoScroll = true };
            host.Controls.Add(page);
            content.Controls.Add(host);
            host.ClientSizeChanged += (_, _) => FitPage(page, host.ClientSize.Width);
        }
        content.ClientSizeChanged += (_, _) => status.MaximumSize = new Size(Math.Max(1, content.ClientSize.Width - 12), 0);
        Controls.Add(root);

        var taskPage = pages[(int)Step.Task];
        taskPage.Controls.Add(LabelFor("Install the standalone app and VST3, and prepare a shared sound library."));
        taskPage.Controls.Add(Buttons(install));
        taskPage.Controls.Add(Buttons(prepare));
        taskPage.Controls.Add(Buttons(other));
        otherOptions.Controls.Add(Buttons(existing, pluginOnly));
        taskPage.Controls.Add(otherOptions);
        taskPage.Controls.Add(requirementStatus);
        runtimeActions = Buttons(download, recheck);
        taskPage.Controls.Add(runtimeActions);

        var sources = pages[(int)Step.Sources];
        sources.Controls.Add(LabelFor("Select the folder containing the original sound files you provide."));
        sources.Controls.Add(Buttons(chooseSource));
        sources.Controls.Add(sourcePath);
        sources.Controls.Add(sourceMessage);
        var roster = Page(2);
        for (var i = 0; i < Banks.Length; ++i)
        {
            roster.Controls.Add(LabelFor(Banks[i].Name), 0, i);
            bankStatus[i].AccessibleName = Banks[i].Name + " verification";
            roster.Controls.Add(bankStatus[i], 1, i);
        }
        sources.Controls.Add(roster);
        sources.Controls.Add(Buttons(files, checkBeside, rescan));

        var method = pages[(int)Step.Method];
        standard.Checked = true;
        method.Controls.Add(LabelFor("Synthesis"), 0, 0);
        method.Controls.Add(Buttons(standard, audioWarhol), 0, 1);
        warholDetail.Checked = warholInk.Checked = warholShortFit.Checked = true;
        warholDetail.AccessibleDescription = "Leave out the shortest-scale details.";
        warholInk.AccessibleDescription = "Leave holes in selected time and frequency regions.";
        warholShortFit.AccessibleDescription = "Stop the fit early.";
        warholStrength.Items.AddRange(WarholStrengths);
        warholStrength.SelectedIndex = 1;
        warholTechniquesRow.Controls.AddRange([warholDetail, warholInk, warholShortFit]);
        warholStrengthRow.Controls.AddRange([LabelFor("Strength"), warholStrength]);
        method.Controls.Add(warholTechniquesRow, 0, 2);
        method.Controls.Add(warholStrengthRow, 0, 3);
        method.Controls.Add(warholRequired, 0, 4);
        method.Controls.Add(LabelFor("Library output"), 0, 5);
        method.Controls.Add(approximate, 0, 6);
        method.Controls.Add(LabelFor("Use the approximation for sounds closer to your originals."), 0, 7);
        method.Controls.Add(residual, 0, 8);
        method.Controls.Add(LabelFor("Use the difference left after subtracting the approximation. The result can sound quite different."), 0, 9);
        fit.Items.AddRange(["0.9", "0.99", "0.999", "0.999999999"]);
        fit.SelectedItem = "0.999";
        method.Controls.Add(Buttons(LabelFor("Fit"), fit), 0, 10);
        method.Controls.Add(fitHelp, 0, 11);

        var noise = pages[(int)Step.Noise];
        noise.Controls.Add(LabelFor("Hold the button or Space for one second to generate the white noise seed for your library."));
        noise.Controls.Add(Buttons(generateNoise, auditionNoise, auditionSynthesis));
        noise.Controls.Add(noiseProgress);
        noise.Controls.Add(noiseStatus);
        var listen = Buttons();
        foreach (var name in AuditionNames)
        {
            var button = ButtonFor(name);
            button.AccessibleName = $"Audition {name}";
            button.Click += (_, _) => PlaySynthesis(name);
            listen.Controls.Add(button);
        }
        var stop = ButtonFor("Stop");
        stop.AccessibleName = "Stop synthesis audition";
        stop.Click += (_, _) => StopSynthesis();
        listen.Controls.Add(stop);
        synthesisAuditions.Controls.Add(LabelFor("Piano comparison"));
        synthesisAuditions.Controls.Add(listen);
        synthesisAuditions.Controls.Add(auditionChoice);
        noise.Controls.Add(synthesisAuditions);
        generateNoise.AccessibleDescription = "Hold the mouse button or Space for one second.";
        generateNoise.MouseDown += (_, eventArgs) =>
        {
            if (eventArgs.Button == MouseButtons.Left) BeginNoiseHold(HoldInput.Mouse);
        };
        generateNoise.MouseUp += (_, eventArgs) =>
        {
            if (eventArgs.Button == MouseButtons.Left && heldBy == HoldInput.Mouse) CancelNoiseHold();
        };
        generateNoise.MouseCaptureChanged += (_, _) =>
        {
            if (heldBy == HoldInput.Mouse && !generateNoise.Capture) CancelNoiseHold();
        };
        generateNoise.MouseLeave += (_, _) =>
        {
            if (heldBy == HoldInput.Mouse) CancelNoiseHold();
        };
        generateNoise.KeyDown += (_, eventArgs) =>
        {
            if (eventArgs.KeyCode == Keys.Space) BeginNoiseHold(HoldInput.Keyboard);
        };
        generateNoise.KeyUp += (_, eventArgs) =>
        {
            if (eventArgs.KeyCode == Keys.Space && heldBy == HoldInput.Keyboard) CancelNoiseHold();
        };
        generateNoise.LostFocus += (_, _) => CancelNoiseHold();
        Deactivate += (_, _) =>
        {
            CancelNoiseHold();
            noisePlayer?.Stop();
            StopSynthesis();
        };
        noiseTimer.Tick += async (_, _) => await UpdateNoiseHold();
        auditionNoise.Click += (_, _) =>
        {
            try
            {
                StopSynthesis();
                noisePlayer?.Play();
            }
            catch (Exception error) { SetStatus(error.Message); }
        };
        auditionSynthesis.Click += async (_, _) => await PrepareSynthesisAuditions();

        var location = pages[(int)Step.Destination];
        location.Controls.Add(LabelFor("Setup saves the generated library in a subfolder here."));
        location.Controls.Add(FolderRow(destination, "Change folder…", () => destinationChosen = true));
        location.Controls.Add(Buttons(advanced));
        advancedOptions.Controls.Add(freshCopy);
        advancedOptions.Controls.Add(keepWorking);
        workingPath = FolderRow(workingFolder, "Change working folder…");
        advancedOptions.Controls.Add(workingPath);
        location.Controls.Add(advancedOptions);
        review.ColumnStyles[0].Width = 31;
        review.ColumnStyles[1].Width = 69;
        pages[(int)Step.Review].Controls.Add(review);

        var work = pages[(int)Step.Working];
        work.Controls.Add(progress);
        work.Controls.Add(new ProgressBar { Dock = DockStyle.Top, Style = ProgressBarStyle.Marquee, Margin = new Padding(4, 10, 4, 12) });
        foreach (var phase in phaseLabels) work.Controls.Add(phase);
        var done = pages[(int)Step.Complete];
        done.Controls.Add(outcome);
        done.Controls.Add(preparedPath);
        done.Controls.Add(Buttons(open, manager));

        install.Click += async (_, _) => await StartTask(TaskKind.Install);
        prepare.Click += async (_, _) => await StartTask(TaskKind.Prepare);
        pluginOnly.Click += async (_, _) => await StartTask(TaskKind.PluginOnly);
        existing.Click += async (_, _) => await UsePreparedLibrary();
        other.Click += (_, _) => { otherExpanded = !otherExpanded; UpdateActions(); };
        advanced.Click += (_, _) => { advancedExpanded = !advancedExpanded; UpdateActions(); };
        keepWorking.CheckedChanged += (_, _) => UpdateActions();
        standard.Click += (_, _) => SelectSynthesis(useWarhol: false);
        audioWarhol.Click += (_, _) => SelectSynthesis(useWarhol: true);
        foreach (var technique in new[] { warholDetail, warholInk, warholShortFit })
            technique.CheckedChanged += (_, _) => SynthesisInputChanged();
        fit.SelectedIndexChanged += (_, _) => SynthesisInputChanged();
        warholStrength.SelectedIndexChanged += (_, _) => UpdateActions();
        approximate.Click += (_, _) => SelectMethod(useResidual: false);
        residual.Click += (_, _) => SelectMethod(useResidual: true);
        chooseSource.Click += async (_, _) =>
        {
            if (PickFolder(sourcePath)) await Inspect();
        };
        checkBeside.Click += async (_, _) => { sourcePath.Text = Path.GetDirectoryName(package)!; await Inspect(); };
        rescan.Click += async (_, _) => await Inspect();
        files.Click += async (_, _) => await ShowRequiredFiles();
        recheck.Click += async (_, _) => await CheckRequirements();
        download.Click += (_, _) => OpenPath(download.Tag as string);
        open.Click += (_, _) => OpenPath(preparedPath.Text);
        manager.Click += (_, _) =>
        {
            using var dialog = new LibraryManager(args => RunLibrary(args));
            dialog.ShowDialog(this);
        };
        next.Click += async (_, _) => await Advance();
        back.Click += (_, _) => ShowStep(step == Step.Review && task == TaskKind.PluginOnly ? Step.Task : step - 1);
        cancel.Click += (_, _) => Close();
        CancelButton = cancel;
        FormClosing += (_, args) => args.Cancel = busy;
        ShowStep(Step.Task);
        Shown += async (_, _) =>
        {
            if (preview is not null) await Rehearse();
            else
            {
                var available = Screen.FromControl(this).WorkingArea.Size;
                Size = new Size(Math.Min(Width, available.Width), Math.Min(Height, available.Height));
                await CheckRequirements();
            }
        };
    }

    protected override bool ShowWithoutActivation => preview is not null;

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            noiseTimer.Dispose();
            ReleaseNoise();
            emphasis.Dispose();
            titleFont.Dispose();
        }
        base.Dispose(disposing);
    }

    private static TableLayoutPanel Page(int columns = 1)
    {
        var page = new TableLayoutPanel { ColumnCount = columns, AutoSize = true, Dock = DockStyle.Top, Margin = Padding.Empty };
        for (var i = 0; i < columns; ++i) page.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f / columns));
        return page;
    }

    private static Label LabelFor(string value) => new() { Text = value, AutoSize = true, Margin = new Padding(4, 4, 4, 4) };
    private static Button ButtonFor(string value) => new() { Text = value, AutoSize = true, MinimumSize = new Size(82, 29) };
    private static RadioButton RadioFor(string value) => new MethodChoice
    {
        Text = value, AutoSize = true, AutoCheck = false, Margin = new Padding(4, 12, 4, 2), TabStop = true
    };
    private static CheckBox CheckFor(string value) => new() { Text = value, AutoSize = true, Margin = new Padding(4, 6, 4, 6) };
    private static TextBox PathDisplay(string name, bool wrap = false)
    {
        var field = new TextBox { ReadOnly = true, Dock = DockStyle.Top, AccessibleName = name, Multiline = wrap };
        if (wrap)
        {
            field.ScrollBars = ScrollBars.Vertical;
            void Fit() => field.Height = 2 * field.Font.Height + 6;
            field.FontChanged += (_, _) => Fit();
            Fit();
        }
        return field;
    }

    private static FlowLayoutPanel Buttons(params Control[] controls)
    {
        var row = new FlowLayoutPanel { AutoSize = true, Dock = DockStyle.Top, WrapContents = true, Margin = Padding.Empty };
        row.Controls.AddRange(controls);
        return row;
    }

    private static void FitPage(TableLayoutPanel page, int width)
    {
        width = Math.Max(1, width - SystemInformation.VerticalScrollBarWidth);
        page.MaximumSize = new Size(width, 0);
        foreach (var label in page.Controls.OfType<Label>())
            label.MaximumSize = new Size(Math.Max(1, width - label.Margin.Horizontal), 0);
    }

    private static TableLayoutPanel FolderRow(TextBox path, string caption, Action? changed = null)
    {
        var row = Page(2);
        row.ColumnStyles[0].Width = 100;
        row.ColumnStyles[1].SizeType = SizeType.AutoSize;
        var label = LabelFor(path.AccessibleName!);
        row.Controls.Add(label, 0, 0);
        row.SetColumnSpan(label, 2);
        var browse = ButtonFor(caption);
        browse.AccessibleName = caption.TrimEnd('…') + " for " + path.AccessibleName;
        browse.Click += (_, _) => { if (PickFolder(path)) changed?.Invoke(); };
        row.Controls.Add(path, 0, 1);
        row.Controls.Add(browse, 1, 1);
        return row;
    }

    private static bool PickFolder(TextBox path)
    {
        using var dialog = new FolderBrowserDialog
        {
            Description = path.AccessibleName ?? "Choose a folder",
            SelectedPath = path.Text,
            ShowNewFolderButton = path.AccessibleName != "Original sound files folder",
        };
        if (dialog.ShowDialog(path.FindForm()) != DialogResult.OK) return false;
        path.Text = dialog.SelectedPath;
        return true;
    }

    private void OpenPath(string? path)
    {
        if (string.IsNullOrEmpty(path)) return;
        try { Process.Start(new ProcessStartInfo(path) { UseShellExecute = true }); }
        catch (Exception error) { SetStatus(error.Message); }
    }

    private void ShowStep(Step page)
    {
        if (step == Step.Noise && page != Step.Noise)
        {
            CancelNoiseHold();
            noisePlayer?.Stop();
            StopSynthesis();
        }
        step = page;
        SetStatus("");
        heading.Text = page switch
        {
            Step.Task => "What would you like to do?",
            Step.Sources => "Find your original sound files",
            Step.Method => "Choose how the sounds are made",
            Step.Noise => "Generate the starting noise",
            Step.Destination => "Choose where to save the library",
            Step.Review => "Review and start",
            Step.Working => task == TaskKind.PluginOnly ? "Installing QnD" : "Preparing your sound library",
            _ => "Setup complete"
        };
        for (var i = 0; i < pages.Length; ++i)
            pages[i].Parent!.Visible = i == (int)page;
        if (page == Step.Review) BuildReview();
        UpdateActions();
        if (page == Step.Sources) (completeSources ? next : chooseSource).Focus();
        else if (page == Step.Method) (audioWarhol.Checked ? audioWarhol : standard).Focus();
        else if (page == Step.Noise) generateNoise.Focus();
        else if (next.Enabled && next.Visible) next.Focus();
        else if (page == Step.Task) install.Focus();
    }

    private void SetStatus(string message)
    {
        status.Text = message;
        status.Visible = message.Length != 0;
    }

    private void SelectMethod(bool useResidual)
    {
        if ((useResidual ? residual : approximate).Checked) return;
        residual.Checked = useResidual;
        approximate.Checked = !useResidual;
        SynthesisInputChanged();
    }

    private void SelectSynthesis(bool useWarhol)
    {
        if (audioWarhol.Checked == useWarhol) return;
        standard.Checked = !useWarhol;
        audioWarhol.Checked = useWarhol;
        SynthesisInputChanged();
    }

    private void SynthesisInputChanged()
    {
        StopSynthesis();
        synthesisClips = null;
        UpdateActions();
    }

    private void StopSynthesis()
    {
        synthesisPlayer?.Stop();
        synthesisPlayer?.Dispose();
        synthesisPlayer = null;
        synthesisWave?.Dispose();
        synthesisWave = null;
    }

    private async Task PrepareSynthesisAuditions()
    {
        if (busy || step != Step.Noise || !audioWarhol.Checked || seed is not uint selectedSeed) return;
        noisePlayer?.Stop();
        StopSynthesis();
        busy = true;
        SetStatus("Preparing the piano comparison…");
        UpdateActions();
        try
        {
            var result = await RunLibrary(["audition-synthesis", "--source-folder", sourcePath.Text,
                "--mode", LibraryOutput, "--fit", fit.Text, "--seed", selectedSeed.ToString(CultureInfo.InvariantCulture),
                "--audio-warhol-techniques", WarholTechniques.ToString(CultureInfo.InvariantCulture)]);
            if (result.GetProperty("seed").GetUInt32() != selectedSeed)
                throw new InvalidOperationException("The audition returned a different noise seed. Try again.");
            var audio = result.GetProperty("audio");
            var clips = new Dictionary<string, byte[]>();
            foreach (var name in AuditionNames)
            {
                var clip = audio.GetProperty(name.ToLowerInvariant()).GetBytesFromBase64();
                if (clip.Length <= 44 || !clip.AsSpan(0, 4).SequenceEqual("RIFF"u8)
                    || !clip.AsSpan(8, 4).SequenceEqual("WAVE"u8))
                    throw new InvalidOperationException("Setup could not read the audition audio.");
                clips.Add(name, clip);
            }
            synthesisClips = clips;
            SetStatus("");
        }
        catch (Exception error) { SetStatus(error.Message); }
        finally
        {
            busy = false;
            UpdateActions();
        }
        if (synthesisClips is not null) synthesisAuditions.SelectNextControl(null, true, true, true, false);
    }

    private void PlaySynthesis(string name)
    {
        if (synthesisClips is null || !synthesisClips.TryGetValue(name, out var clip)) return;
        SelectAuditionStrength(name);
        SetStatus("");
        try
        {
            noisePlayer?.Stop();
            StopSynthesis();
            synthesisWave = new MemoryStream(clip, writable: false);
            synthesisPlayer = new SoundPlayer(synthesisWave);
            synthesisPlayer.Play();
        }
        catch (Exception error)
        {
            StopSynthesis();
            SetStatus(error.Message);
        }
    }

    private void SelectAuditionStrength(string name)
    {
        var index = Array.IndexOf(WarholStrengths, name);
        if (index >= 0) warholStrength.SelectedIndex = index;
    }

    private void BeginNoiseHold(HoldInput input)
    {
        if (step != Step.Noise || busy || heldBy != HoldInput.None) return;
        heldBy = input;
        SetStatus("");
        noisePlayer?.Stop();
        StopSynthesis();
        noiseStatus.Text = "Keep holding…";
        noiseProgress.Value = 0;
        noiseHold.Restart();
        noiseTimer.Start();
    }

    private void CancelNoiseHold()
    {
        heldBy = HoldInput.None;
        noiseTimer.Stop();
        noiseHold.Reset();
        if (step == Step.Noise && !busy) ShowNoiseState();
    }

    private void ShowNoiseState()
    {
        noiseProgress.Value = seed.HasValue ? NoiseHoldMilliseconds : 0;
        noiseStatus.Text = seed.HasValue ? "Noise ready." : "";
        generateNoise.Text = seed.HasValue ? "Hold to regenerate" : "Hold to generate";
    }

    private void ReleaseNoise()
    {
        StopSynthesis();
        synthesisClips = null;
        noisePlayer?.Stop();
        noisePlayer?.Dispose();
        noisePlayer = null;
        noiseWave?.Dispose();
        noiseWave = null;
        seed = null;
    }

    private async Task UpdateNoiseHold()
    {
        if (heldBy == HoldInput.None || busy) return;
        noiseProgress.Value = (int)Math.Min(noiseHold.ElapsedMilliseconds, NoiseHoldMilliseconds);
        if (noiseProgress.Value < NoiseHoldMilliseconds) return;
        noiseTimer.Stop();
        busy = true;
        noiseStatus.Text = "Generating noise…";
        UpdateActions();
        try
        {
            var result = await Run(["noise-seed"]);
            var value = result.GetProperty("seed").GetUInt32();
            var bytes = result.GetProperty("wav").GetBytesFromBase64();
            ReleaseNoise();
            seed = value;
            noiseWave = new MemoryStream(bytes, writable: false);
            noisePlayer = new SoundPlayer(noiseWave);
        }
        catch (Exception error) { SetStatus(error.Message); }
        finally
        {
            busy = false;
            ShowNoiseState();
            UpdateActions();
        }
    }

    private void UpdateActions()
    {
        var numbered = task != TaskKind.PluginOnly && step is >= Step.Sources and <= Step.Review;
        guide.Visible = numbered;
        for (var i = 0; i < stepLabels.Length; ++i)
        {
            var selected = (int)step == i + 1;
            stepLabels[i].Text = $"{i + 1}. {StepNames[i]}";
            stepLabels[i].Font = selected ? emphasis : Font;
            stepLabels[i].ForeColor = selected ? SystemColors.WindowText : SystemColors.GrayText;
        }
        install.Enabled = prepare.Enabled = existing.Enabled = pluginOnly.Enabled = runtimeReady && !busy;
        other.Enabled = chooseSource.Enabled = checkBeside.Enabled = files.Enabled = !busy;
        otherOptions.Visible = otherExpanded;
        other.Text = otherExpanded ? "Hide other options" : "Other options…";
        runtimeActions.Visible = !runtimeReady && !busy;
        recheck.Enabled = !busy;
        download.Enabled = !busy && download.Tag is string;
        sourcePath.Visible = sourcePath.TextLength != 0;
        rescan.Enabled = sourcePath.TextLength != 0 && !busy;
        chooseSource.Text = sourcePath.TextLength == 0 ? "Choose original files folder…" : "Change original files folder…";
        fitHelp.Text = audioWarhol.Checked ? "Fit sets the baseline for the selected techniques."
            : residual.Checked ? "A higher fit changes what remains after subtraction."
                               : "A higher fit makes the approximation closer to the original.";
        fit.Enabled = (approximate.Checked || residual.Checked) && !busy;
        warholTechniquesRow.Visible = warholStrengthRow.Visible = audioWarhol.Checked;
        warholTechniquesRow.Enabled = warholStrengthRow.Enabled = !busy;
        warholRequired.Visible = audioWarhol.Checked && WarholTechniques == 0;
        auditionNoise.Enabled = seed.HasValue && !busy;
        auditionSynthesis.Visible = audioWarhol.Checked && synthesisClips is null;
        auditionSynthesis.Enabled = seed.HasValue && !busy;
        synthesisAuditions.Visible = audioWarhol.Checked && synthesisClips is not null;
        synthesisAuditions.Enabled = !busy;
        auditionChoice.Text = $"Library strength  {warholStrength.Text}";
        advanced.Text = advancedExpanded ? "Hide advanced options" : "Advanced options…";
        advancedOptions.Visible = advancedExpanded;
        workingPath.Visible = keepWorking.Checked;
        next.Text = step switch
        {
            Step.Sources => "Choose sound method",
            Step.Method => "Generate starting noise",
            Step.Noise => "Choose library location",
            Step.Destination => "Review setup",
            Step.Review when retryLibrary is not null => "Retry library selection",
            Step.Review when task == TaskKind.Prepare => "Prepare library",
            Step.Review when task == TaskKind.PluginOnly => "Install QnD",
            Step.Review => "Prepare and install",
            Step.Complete => "Finish",
            _ => ""
        };
        next.Visible = step is >= Step.Sources and <= Step.Review || step == Step.Complete;
        next.Enabled = !busy && step switch
        {
            Step.Sources => completeSources,
            Step.Method => (approximate.Checked || residual.Checked) && (!audioWarhol.Checked || WarholTechniques != 0),
            Step.Noise => seed.HasValue,
            Step.Destination or Step.Review or Step.Complete => true,
            _ => false
        };
        back.Visible = step is >= Step.Sources and <= Step.Review;
        back.Enabled = back.Visible && !busy && retryLibrary is null;
        cancel.Visible = step != Step.Complete;
        cancel.Enabled = !busy;
        AcceptButton = step switch
        {
            Step.Task when runtimeReady => install,
            Step.Sources when !completeSources && !busy => chooseSource,
            _ when next.Enabled => next,
            _ => null
        };
    }

    private void BuildReview()
    {
        review.SuspendLayout();
        while (review.Controls.Count > 0) review.Controls[0].Dispose();
        review.RowCount = 0;
        if (task != TaskKind.PluginOnly)
        {
            ReviewRow("Original sound files", sourcePath.Text, true);
            ReviewRow("Sound banks", string.Join(", ", Banks.Select(bank => bank.Name)));
            ReviewRow("Synthesis", audioWarhol.Checked ? $"Audio-Warhol · {warholStrength.Text}" : "Standard");
            if (audioWarhol.Checked)
                ReviewRow("Techniques", string.Join(", ", new[] { warholDetail, warholInk, warholShortFit }
                    .Where(technique => technique.Checked).Select(technique => technique.Text)));
            ReviewRow("Library output", $"{(residual.Checked ? "Residual" : "Approximation")} · Fit {fit.Text}");
            ReviewRow("Noise seed", seed!.Value.ToString(CultureInfo.InvariantCulture));
            ReviewRow("Prepared library folder", destination.Text, true);
            if (keepWorking.Checked) ReviewRow("Working waveforms", workingFolder.Text, true);
            if (freshCopy.Checked) ReviewRow("Existing libraries", "Keep earlier packages and prepare a fresh copy.");
        }
        else ReviewRow("Sound library", "Prepare sounds later from the Setup start page.");
        if (task != TaskKind.Prepare)
        {
            var common = Environment.GetFolderPath(Environment.SpecialFolder.CommonProgramFiles);
            ReviewRow("Standalone", "ROMnezia QnD in the Start menu");
            ReviewRow("VST3 folder", Path.Combine(common, "VST3"), true);
            ReviewRow("Administrator approval", "Windows asks for approval when installation begins.");
        }
        review.ResumeLayout();
    }

    private void ReviewRow(string name, string value, bool path = false)
    {
        var title = LabelFor(name);
        title.Font = emphasis;
        Control detail = path ? PathDisplay(name, wrap: true) : LabelFor(value);
        detail.Text = value;
        if (detail is Label label)
        {
            void Fit() => label.MaximumSize = new Size(Math.Max(1, (int)(review.Width * .69) - 12), 0);
            detail.SizeChanged += (_, _) => Fit();
            Fit();
        }
        var row = review.RowCount++;
        review.Controls.Add(title, 0, row);
        review.Controls.Add(detail, 1, row);
    }

    private async Task CheckRequirements()
    {
        busy = true;
        runtimeReady = false;
        download.Tag = null;
        requirementStatus.Text = "Checking Setup requirements…";
        UpdateActions();
        try
        {
            if (!File.Exists(package)) throw new FileNotFoundException("Place the matching Windows MSI beside Setup.");
            var result = await Run(["prerequisites"]);
            runtimeReady = StringProperty(result, "status") == "ready";
            download.Tag = StringProperty(result, "downloadUrl");
            requirementStatus.Text = runtimeReady ? "" : StringProperty(result, "message") ?? "Could not check the Windows runtime.";
        }
        catch (Exception error) { requirementStatus.Text = error.Message; }
        finally
        {
            busy = false;
            UpdateActions();
        }
    }

    private async Task StartTask(TaskKind picked)
    {
        if (!runtimeReady || busy) return;
        SetStatus("");
        busy = true;
        UpdateActions();
        try
        {
            if (picked == TaskKind.Prepare)
            {
                var args = new List<string> { "installed" };
                AddRehearsalProfile(args, useInstalledFixture: true);
                await Run(args);
            }
            if (!destinationChosen && picked != TaskKind.PluginOnly && !options.ContainsKey("--preview-library-folder"))
            {
                var current = await RunLibrary(["active"]);
                var path = StringProperty(current, "path");
                destination.Text = path is null ? defaultDestination : Path.GetDirectoryName(path) ?? defaultDestination;
            }
            task = picked;
            retryLibrary = null;
            ReleaseNoise();
            ShowNoiseState();
            ShowStep(task == TaskKind.PluginOnly ? Step.Review : Step.Sources);
        }
        catch (Exception error) { SetStatus(error.Message); }
        finally
        {
            busy = false;
            UpdateActions();
        }
        if (step == Step.Sources && sourcePath.TextLength == 0)
        {
            if (preview is null && options.TryGetValue("--source-folder", out var folder))
            {
                sourcePath.Text = folder;
                await Inspect();
            }
            else chooseSource.Focus();
        }
    }

    private void AddRehearsalProfile(List<string> args, bool useInstalledFixture = false)
    {
        if (rehearsal is null) return;
        args.AddRange(["--profile-root", Path.Combine(rehearsal, "profile")]);
        if (useInstalledFixture && installedFixture is not null) args.AddRange(["--installed-bundle", installedFixture]);
    }

    private Task<JsonElement> RunLibrary(string[] arguments, bool complete = false)
    {
        var args = new List<string> { "library", arguments[0], destination.Text, "--msi", package };
        args.AddRange(arguments.Skip(1));
        if (complete) args.Add("--complete-library");
        AddRehearsalProfile(args);
        return Run(args);
    }

    private async Task UsePreparedLibrary()
    {
        var folder = LibraryManager.ChoosePackage(this, destination.Text);
        if (folder is null) return;
        busy = true;
        UpdateActions();
        SetStatus("Verifying the prepared library…");
        try
        {
            await RunLibrary(["restore", "--package", folder], complete: true);
            SetStatus("Library selected. Reload QnD in your DAW to use it.");
        }
        catch (Exception error) { SetStatus(error.Message); }
        finally
        {
            busy = false;
            UpdateActions();
        }
    }

    private async Task Inspect()
    {
        StopSynthesis();
        synthesisClips = null;
        completeSources = false;
        sourceReport = default;
        foreach (var label in bankStatus) label.Text = "Checking…";
        sourceMessage.Text = "Checking the selected folder…";
        SetStatus("");
        busy = true;
        UpdateActions();
        try { ShowSourceResults(await Run(["inspect", sourcePath.Text, "--msi", package, "--no-note"])); }
        catch (Exception error)
        {
            foreach (var label in bankStatus) label.Text = "Not checked";
            sourceMessage.Text = "Setup could not check this folder. Choose another folder or scan again.";
            SetStatus(error.Message);
        }
        finally
        {
            busy = false;
            UpdateActions();
        }
        (completeSources ? next : chooseSource).Focus();
    }

    private static IEnumerable<JsonElement> BankInputs(JsonElement report, string key)
    {
        if (!report.TryGetProperty(key, out var bank)) return [];
        if (key == "input") return [bank];
        return bank.TryGetProperty("inputs", out var items) ? items.EnumerateArray().ToArray() : [];
    }

    private void ShowSourceResults(JsonElement report)
    {
        sourceReport = report;
        var verified = 0;
        for (var i = 0; i < Banks.Length; ++i)
        {
            var key = Banks[i].Key;
            var bank = report.GetProperty(key);
            var inputs = BankInputs(report, key).ToArray();
            var ready = key == "input" ? StringProperty(bank, "status") == "Found" : StringProperty(bank, "status") == "found";
            if (ready) ++verified;
            bankStatus[i].Text = ready ? "Verified"
                : inputs.Any(input => StringProperty(input, "status") == "Wrong version") ? "Wrong version"
                : inputs.Length == 0 ? "Setup files missing" : "Missing files";
        }
        completeSources = verified == Banks.Length;
        sourceMessage.Text = completeSources ? "All six sound banks verified."
            : $"{verified} of 6 sound banks verified. View the required files, then add or replace files and scan again.";
    }

    private async Task ShowRequiredFiles()
    {
        try
        {
            if (sourceReport.ValueKind != JsonValueKind.Object)
            {
                busy = true;
                UpdateActions();
                sourceReport = await Run(["inspect", Path.GetDirectoryName(package)!, "--msi", package, "--requirements-only"]);
            }
            var list = new StringBuilder();
            foreach (var bank in Banks)
            {
                list.AppendLine(bank.Name);
                var inputs = BankInputs(sourceReport, bank.Key).ToArray();
                if (inputs.Length == 0) list.AppendLine("  The matching Setup files for this bank are missing.");
                foreach (var input in inputs)
                {
                    var name = StringProperty(input, "filename");
                    var alias = StringProperty(input, "sidecar");
                    var state = StringProperty(input, "status");
                    list.Append("  ").Append(name);
                    if (alias is not null && !string.Equals(alias, name, StringComparison.OrdinalIgnoreCase))
                        list.Append("  (").Append(alias).Append(')');
                    if (state != "Not checked") list.Append("  ·  ").Append(state);
                    list.AppendLine();
                    list.Append("    SHA-256  ").AppendLine(StringProperty(input, "sha256"));
                }
                list.AppendLine();
            }
            using var dialog = new Form
            {
                Text = "Original sound files required by QnD", Owner = this, StartPosition = FormStartPosition.CenterParent,
                ClientSize = new Size(648, 420), MinimizeBox = false, MaximizeBox = false, AutoScaleMode = AutoScaleMode.Dpi
            };
            var close = ButtonFor("Close");
            var save = ButtonFor("Save file list…");
            var actions = Buttons(close, save);
            actions.FlowDirection = FlowDirection.RightToLeft;
            actions.Dock = DockStyle.Bottom;
            var readout = new TextBox
            {
                Dock = DockStyle.Fill, Text = list.ToString(), ReadOnly = true, Multiline = true,
                ScrollBars = ScrollBars.Both, WordWrap = false, AccessibleName = "Required files by sound bank"
            };
            dialog.Controls.Add(readout);
            dialog.Controls.Add(actions);
            close.Click += (_, _) => dialog.Close();
            dialog.CancelButton = close;
            save.Click += (_, _) =>
            {
                using var picker = new SaveFileDialog { Filter = "Text files (*.txt)|*.txt", FileName = "ROMnezia-QnD-Required-Files.txt" };
                if (picker.ShowDialog(dialog) != DialogResult.OK) return;
                try { File.WriteAllText(picker.FileName, readout.Text); }
                catch (Exception error) { MessageBox.Show(dialog, error.Message, dialog.Text); }
            };
            dialog.ShowDialog(this);
        }
        catch (Exception error) { SetStatus(error.Message); }
        finally
        {
            busy = false;
            UpdateActions();
        }
    }

    private async Task Advance()
    {
        if (busy || !next.Enabled) return;
        switch (step)
        {
            case Step.Sources: ShowStep(Step.Method); break;
            case Step.Method: ShowStep(Step.Noise); break;
            case Step.Noise: ShowStep(Step.Destination); break;
            case Step.Destination:
                busy = true;
                UpdateActions();
                SetStatus("");
                try
                {
                    var args = new List<string> { "validate-folders", destination.Text };
                    if (keepWorking.Checked) args.AddRange(["--provenance-parent", workingFolder.Text]);
                    await Run(args);
                    ShowStep(Step.Review);
                }
                catch (Exception error) { SetStatus(error.Message); }
                finally
                {
                    busy = false;
                    UpdateActions();
                }
                if (step == Step.Review) next.Focus();
                break;
            case Step.Review: await Commit(); break;
            case Step.Complete: Close(); break;
        }
    }

    private async Task Commit()
    {
        var retry = retryLibrary;
        var args = new List<string>();
        if (task == TaskKind.Prepare)
        {
            args.AddRange(["prepare-and-select", sourcePath.Text, destination.Text, "--msi", package]);
            AddRehearsalProfile(args, useInstalledFixture: true);
        }
        else
        {
            args.AddRange([rehearsal is null ? "install" : "extract", package, destination.Text]);
            if (rehearsal is not null)
            {
                args.AddRange(["--image", Path.Combine(rehearsal, "image")]);
                AddRehearsalProfile(args);
            }
        }
        args.Add("--progress");
        if (task == TaskKind.PluginOnly) args.Add("--programs-only");
        else
        {
            if (task == TaskKind.Install) args.AddRange(["--complete-library", "--source-folder", sourcePath.Text]);
            args.AddRange(["--mode", LibraryOutput, "--fit", fit.Text]);
            args.AddRange(["--seed", seed!.Value.ToString(CultureInfo.InvariantCulture)]);
            if (audioWarhol.Checked)
                args.AddRange(["--audio-warhol-techniques", WarholTechniques.ToString(CultureInfo.InvariantCulture),
                    "--audio-warhol-strength", WarholStrength]);
            if (freshCopy.Checked) args.Add("--fresh-copy");
            if (keepWorking.Checked) args.AddRange(["--provenance-parent", workingFolder.Text]);
        }
        busy = true;
        ShowStep(Step.Working);
        ShowProgress(retry is not null ? "select-library" : task == TaskKind.PluginOnly ? "install-programs" : "check-inputs");
        try
        {
            if (preview is not null) CapturePage("working");
            if (retry is not null)
            {
                await RunLibrary(["restore", "--package", retry], complete: true);
                retryLibrary = null;
                Finish(retry, false);
                return;
            }
            var result = await Run(args, ShowProgress);
            var payload = result.GetProperty("payload");
            var reboot = payload.GetProperty("rebootRequired").GetBoolean();
            var folder = result.TryGetProperty("media", out var media) ? StringProperty(media, "cache") : null;
            if (task != TaskKind.PluginOnly && string.IsNullOrEmpty(folder))
                throw new InvalidOperationException("Setup did not report the prepared library folder.");
            if (preview is not null)
                File.WriteAllText(Path.Combine(preview, "setup-result.json"), result.GetRawText());
            if (folder is not null && !reboot && StringProperty(payload, "registration") is null)
            {
                retryLibrary = folder;
                ShowStep(Step.Review);
                ShowSelectionFailure(StringProperty(payload, "librarySelectionError") ?? "Setup did not save the library selection.");
                return;
            }
            Finish(folder, reboot);
        }
        catch (RunnerFailure error) when (StringProperty(error.Result, "status") == "needs_media")
        {
            ShowSourceResults(error.Result);
            ShowStep(Step.Sources);
            SetStatus("The source files changed. Check the affected banks and scan again.");
        }
        catch (Exception error)
        {
            var result = error is RunnerFailure runnerFailure ? runnerFailure.Result : default;
            var correction = Step.Review;
            if (StringProperty(result, "stage") == "check-inputs")
            {
                correction = Step.Sources;
                completeSources = false;
                sourceReport = default;
                foreach (var label in bankStatus) label.Text = "Not checked";
                sourceMessage.Text = "Choose an available source folder or scan again.";
            }
            if (StringProperty(result, "target") == "folder") correction = Step.Destination;
            ShowStep(correction);
            if (retryLibrary is not null) ShowSelectionFailure(error.Message);
            else SetStatus(error.Message);
        }
        finally
        {
            busy = false;
            UpdateActions();
            if (step != Step.Sources && next.Visible && next.Enabled) next.Focus();
        }
    }

    private void ShowSelectionFailure(string message)
    {
        var completed = task == TaskKind.Install ? "QnD is installed and the new library is prepared."
            : "The new library is prepared.";
        SetStatus($"{completed} Setup could not select it. Your previous library is still selected. {message}");
    }

    private void Finish(string? folder, bool reboot)
    {
        preparedPath.Text = folder ?? "";
        preparedPath.Visible = open.Visible = folder is not null;
        outcome.Text = reboot
            ? folder is null ? "Restart Windows to finish installing QnD."
                : "Restart Windows to finish installing QnD. Then open Setup, choose Other options and Use a prepared library, and select library-receipt.json in this folder."
            : task switch
            {
                TaskKind.Prepare => "Your new library is selected. Reopen the standalone app or reload QnD in your DAW.",
                TaskKind.Install => $"Open ROMnezia QnD from the Start menu, or open {hostName} in your DAW.",
                _ => "QnD is installed. Open it from the Start menu or your DAW. To add sounds, return to Setup."
            };
        ShowStep(Step.Complete);
    }

    private void ShowProgress(string code)
    {
        if (code == "extract-programs") code = "install-programs";
        var current = Array.FindIndex(ProgressStages, stage => stage.Code == code);
        if (current < 0) return;
        progress.Text = ProgressStages[current].Title + "…";
        for (var i = 0; i < phaseLabels.Length; ++i)
        {
            var visible = retryLibrary is not null ? i == 4
                : task == TaskKind.PluginOnly ? i == 3 : task != TaskKind.Prepare || i != 3;
            phaseLabels[i].Visible = visible;
            phaseLabels[i].Text = i < current ? $"Done   {ProgressStages[i].Title}"
                : i == current ? $"Now    {ProgressStages[i].Title}" : $"Next   {ProgressStages[i].Title}";
        }
    }

    private async Task<JsonElement> Run(IEnumerable<string> arguments, Action<string>? reportProgress = null)
    {
        if (!File.Exists(python)) throw new FileNotFoundException("The Setup preparation runtime could not be found.");
        if (!File.Exists(runner)) throw new FileNotFoundException("The Setup preparation files could not be found.");
        var info = new ProcessStartInfo(python)
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
        };
        foreach (var argument in new[] { "-B", "-X", "utf8", runner }.Concat(arguments)) info.ArgumentList.Add(argument);
        using var process = Process.Start(info) ?? throw new InvalidOperationException("Could not start library preparation.");
        var output = process.StandardOutput.ReadToEndAsync();
        var errors = ReadProgress(process.StandardError, reportProgress);
        await process.WaitForExitAsync();
        var result = await output;
        var error = await errors;
        if (string.IsNullOrWhiteSpace(result))
            throw new InvalidOperationException(string.IsNullOrWhiteSpace(error) ? "Setup returned no result." : error.Trim());
        using var document = JsonDocument.Parse(result);
        var data = document.RootElement.Clone();
        if (process.ExitCode != 0)
            throw new RunnerFailure(data, StringProperty(data, "message") ?? "Setup could not use the source files.");
        return data;
    }

    private static string? StringProperty(JsonElement data, string name) =>
        data.ValueKind == JsonValueKind.Object && data.TryGetProperty(name, out var value)
        && value.ValueKind == JsonValueKind.String ? value.GetString() : null;

    private static async Task<string> ReadProgress(StreamReader stream, Action<string>? report)
    {
        const string prefix = "QND_SETUP_PHASE ";
        var diagnostics = new StringBuilder();
        while (await stream.ReadLineAsync() is { } line)
        {
            if (line.StartsWith(prefix, StringComparison.Ordinal)) report?.Invoke(line[prefix.Length..]);
            else diagnostics.AppendLine(line);
        }
        return diagnostics.ToString();
    }

    private async Task Rehearse()
    {
        try
        {
            Directory.CreateDirectory(preview!);
            ScalePreview();
            await CheckRequirements();
            Require(runtimeReady, requirementStatus.Text);
            CapturePage("start");
            var intended = options.GetValueOrDefault("--preview-task") switch
            {
                "prepare" => TaskKind.Prepare, "plugin-only" => TaskKind.PluginOnly, _ => TaskKind.Install
            };
            await StartTask(intended);
            if (intended != TaskKind.PluginOnly)
            {
                Require(step == Step.Sources, status.Text);
                CapturePage("source-files");
                if (!options.TryGetValue("--source-folder", out var folder)) return;
                sourcePath.Text = folder;
                await Inspect();
                CapturePage("source-checked");
                if (!completeSources)
                {
                    Require(!next.Enabled, "Incomplete sources enabled continuation.");
                    return;
                }
                await Advance();
                CapturePage("sound-method");
                Require(step == Step.Method && standard.Checked && !audioWarhol.Checked && !next.Enabled,
                    $"Sound method should require a choice. Page {step}, Approximation {approximate.Checked}, Residual {residual.Checked}.");
                Require(standard.CanSelect && audioWarhol.CanSelect && approximate.CanSelect && residual.CanSelect,
                    "Synthesis and output choices must be keyboard-reachable.");
                SelectMethod(options.GetValueOrDefault("--preview-method") == "residual");
                if (options.GetValueOrDefault("--preview-synthesis") == "audio-warhol")
                {
                    SelectSynthesis(useWarhol: true);
                    Require(audioWarhol.Checked && WarholTechniques == 7 && WarholStrength == "medium" && next.Enabled,
                        "Audio-Warhol should start with every technique at Medium.");
                    CapturePage("audio-warhol-method");
                    warholDetail.Checked = warholInk.Checked = warholShortFit.Checked = false;
                    Require(!next.Enabled && warholRequired.Visible, "An empty Audio-Warhol recipe enabled continuation.");
                    warholDetail.Checked = warholInk.Checked = warholShortFit.Checked = true;
                }
                await Advance();
                Require(step == Step.Noise && !next.Enabled && !auditionNoise.Enabled && !auditionSynthesis.Enabled,
                    "Generate the seed before continuing.");
                CapturePage("starting-noise");
                BeginNoiseHold(HoldInput.Keyboard);
                CancelNoiseHold();
                Require(!seed.HasValue && noiseProgress.Value == 0, "A short hold must not generate a seed.");
                BeginNoiseHold(HoldInput.Keyboard);
                var deadline = Stopwatch.StartNew();
                while (!seed.HasValue && deadline.Elapsed < TimeSpan.FromSeconds(10) && status.Text.Length == 0)
                    await Task.Delay(30);
                CancelNoiseHold();
                Require(seed.HasValue && next.Enabled && auditionNoise.Enabled, status.Text);
                File.WriteAllText(Path.Combine(preview!, "seed.txt"), seed!.Value.ToString(CultureInfo.InvariantCulture));
                File.WriteAllBytes(Path.Combine(preview!, "starting-noise.wav"), noiseWave!.ToArray());
                CapturePage("noise-ready");
                if (audioWarhol.Checked)
                {
                    Require(auditionSynthesis.Enabled, "Audio-Warhol should be ready to audition after generating noise.");
                    await PrepareSynthesisAuditions();
                    Require(synthesisClips is not null && synthesisAuditions.Visible, status.Text);
                    foreach (var (name, clip) in synthesisClips!)
                        File.WriteAllBytes(Path.Combine(preview!, $"synthesis-{name.ToLowerInvariant()}.wav"), clip);
                    SelectAuditionStrength("Collapse");
                    Require(WarholStrength == "collapse", "Audition selection did not update the library strength.");
                    SelectAuditionStrength("Standard");
                    Require(WarholStrength == "collapse" && audioWarhol.Checked, "Standard audition should leave the library choice intact.");
                    CapturePage("synthesis-audition");
                    ShowStep(Step.Method);
                    var useResidual = residual.Checked;
                    SelectMethod(!useResidual);
                    Require(synthesisClips is null && seed.HasValue, "Changing output should clear only the synthesis comparison.");
                    SelectMethod(useResidual);
                    await Advance();
                    Require(step == Step.Noise && auditionSynthesis.Enabled && WarholStrength == "collapse",
                        "The comparison should be available again with the previously selected strength.");
                }
                await Advance();
                Require(step == Step.Destination, status.Text);
                CapturePage("library-location");
                await Advance();
            }
            Require(step == Step.Review, status.Text);
            CapturePage("review");
            if (options.ContainsKey("--capture-only")) return;
            await Advance();
            Require(step == Step.Complete, status.Text);
            CapturePage("finished");
        }
        catch (Exception error)
        {
            File.WriteAllText(Path.Combine(preview!, "preview-error.txt"), error.Message);
            Environment.ExitCode = 1;
        }
        finally { Close(); }
    }

    private static void Require(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message.Length == 0 ? "Unexpected Setup page." : message);
    }

    private void ScalePreview()
    {
        if (!options.TryGetValue("--preview-scale", out var scale)) return;
        var dpi = int.Parse(scale, System.Globalization.CultureInfo.InvariantCulture) * .96f;
        var ratio = dpi / DeviceDpi;
        Scale(new SizeF(ratio, ratio));
        // A private desktop uses the host monitor's DPI. Scale the preview's
        // text as well as its control bounds when exercising other DPI layouts.
        Font = new Font(Font.FontFamily, Font.Size * ratio, Font.Style);
        emphasis.Dispose();
        emphasis = new Font(Font, FontStyle.Bold);
        var title = new Font(titleFont.FontFamily, titleFont.Size * ratio, titleFont.Style);
        heading.Font = title;
        titleFont.Dispose();
        titleFont = title;
        ClientSize = new Size((int)(700 * dpi / 96), (int)(548 * dpi / 96));
    }

    private void CapturePage(string name)
    {
        PerformLayout();
        using var bitmap = new Bitmap(ClientSize.Width, ClientSize.Height);
        Controls[0].DrawToBitmap(bitmap, new Rectangle(Point.Empty, ClientSize));
        bitmap.Save(Path.Combine(preview!, name + ".png"));
    }
}
