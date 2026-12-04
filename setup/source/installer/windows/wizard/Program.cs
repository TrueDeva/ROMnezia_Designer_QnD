using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.Json;

namespace Romnezia.Setup;

internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        ApplicationConfiguration.Initialize();
        if (args.Length == 1 && args[0] == "--check-package")
        {
            try
            {
                using var checkedBundle = SetupBundle.Open();
                return checkedBundle.Manifest is null ? 1 : 0;
            }
            catch (Exception) { return 1; }
        }
        try
        {
            var options = new Dictionary<string, string>();
            for (var i = 0; i < args.Length; ++i)
            {
                var option = args[i];
                if (option is "--capture-only" or "--preview-compact" or "--preview-contrast" or "--preview-license-only" or "--preview-polish")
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
                        or "--preview-library-folder" or "--installed-bundle"
                        or "--preview-unwritable-folder" or "--preview-recovery-msi" => Path.GetFullPath(value),
                    _ => throw new ArgumentException($"Invalid Setup option {option}.")
                });
            }
            using var bundle = SetupBundle.Open();
            if (bundle.Embedded && (options.ContainsKey("--msi") || options.ContainsKey("--python")))
                throw new ArgumentException("This Setup executable contains its own runtime and program installer.");
            using var wizard = new Wizard(options, bundle);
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

internal sealed partial class Wizard : Form
{
    private enum TaskKind { Install, Prepare, PluginOnly }
    private enum Step { Task, License, Sources, Method, Warhol, Noise, Destination, Review, Working, Complete, Finish }
    private enum HoldInput { None, Mouse, Keyboard }
    private static readonly (string Key, string Name)[] Banks =
    [
        ("input", "General MIDI"), ("sc55", "55 Series"), ("mu10", "Experimental Oboe"),
        ("mt32", "LA Tones"), ("canvas", "Studio Bank and 88 Series"), ("virtual", "Virtual Bank")
    ];
    private static readonly (Step Page, string Name)[] WarholSoundSteps =
    [
        (Step.Sources, "Original files"), (Step.Method, "Sound method"), (Step.Warhol, "Audio-Warhol"),
        (Step.Noise, "Starting noise"), (Step.Destination, "Library location"), (Step.Review, "Review")
    ];
    private static readonly (Step Page, string Name)[] StandardSoundSteps =
        [.. WarholSoundSteps.Where(item => item.Page != Step.Warhol)];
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
    private readonly string package, python, runner, defaultDestination, sourceBeside;
    private readonly string? payloadManifest;
    private JsonElement legacyInstall;
    private readonly string? preview, rehearsal, installedFixture;
    private readonly string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
    private readonly TableLayoutPanel[] pages = Enum.GetValues<Step>().Select(_ => Page()).ToArray();
    private readonly Panel content = new() { Dock = DockStyle.Fill };
    private readonly TableLayoutPanel guide = Page(WarholSoundSteps.Length);
    private readonly Label[] stepLabels = WarholSoundSteps.Select(_ => LabelFor("")).ToArray();
    private (Step Page, string Name)[] SoundSteps => audioWarhol.Checked ? WarholSoundSteps : StandardSoundSteps;
    private readonly Label heading = LabelFor("");
    private readonly Label status = LabelFor("");
    private readonly Button back = ButtonFor("Back");
    private readonly Button next = ButtonFor("");
    private readonly Button cancel = ButtonFor("Cancel");

    private readonly Button install = WelcomeAction("📦", "Install ROMnézia QnD and prepare sounds (Recommended)");
    private readonly Button prepare = WelcomeAction("🎹", "Prepare sound library");
    private readonly Button pluginOnly = WelcomeAction("💿", "Install VST3 and Standalone");
    private readonly Button welcomeManager = WelcomeAction("📁", "Library Manager…");
    private readonly Button download = ButtonFor("Microsoft download");
    private readonly Button recheck = ButtonFor("Check again");
    private readonly Label requirementStatus = LabelFor("");

    private readonly FlowLayoutPanel runtimeActions;

    private readonly TextBox destination = PathDisplay("Library destination");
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
    private Font emphasis = new(SystemFonts.MessageBoxFont ?? SystemFonts.DefaultFont, FontStyle.Bold);
    private Font titleFont = new("Segoe UI", 20, FontStyle.Bold);

    private Step step;
    private TaskKind task;
    private bool busy, runtimeReady, completeSources, advancedExpanded, destinationChosen;
    private string? retryLibrary;
    private JsonElement sourceReport;

    internal Wizard(IReadOnlyDictionary<string, string> options, SetupBundle bundle)
    {
        this.options = options;
        bundleRoot = bundle.Root;
        var support = Path.Combine(bundleRoot, "support");
        payloadManifest = options.ContainsKey("--msi") ? null : bundle.Manifest;
        using var configuration = JsonDocument.Parse(File.ReadAllText(Path.Combine(support, "config", "version.json")));
        targetVersion = configuration.RootElement.GetProperty("product_version").GetString()!;
        package = options.GetValueOrDefault("--msi") ??
            Path.Combine(AppContext.BaseDirectory, $"ROMnezia-QnD-{targetVersion}-win64-local.msi");
        sourceBeside = payloadManifest is null ? Path.GetDirectoryName(package)!
            : Path.GetDirectoryName(Environment.ProcessPath!)!;
        python = options.GetValueOrDefault("--python") ?? Path.Combine(bundle.Root, "runtime", "python.exe");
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
            (rehearsal is null ? Path.Combine(common, "Gehenna2035", "GehennaAudio", "ROMneziaQnD", "Assets") : Path.Combine(rehearsal, "library"));
        destination.Text = defaultDestination;
        workingFolder.Text = rehearsal is null
            ? Path.Combine(local, "Gehenna2035", "ROMneziaDesignerQnD", "Provenance") : Path.Combine(rehearsal, "provenance");

        BuildInstrumentCase();

        var taskPage = pages[(int)Step.Task];
        foreach (var action in new[] { install, prepare, pluginOnly })
        {
            action.AutoSize = false;
            action.Dock = DockStyle.Top;
            taskPage.Controls.Add(action);
            if (action == prepare)
                taskPage.Controls.Add(WelcomeOutcome("Build a library for the matching QnD installation."));
            else if (action == pluginOnly)
                taskPage.Controls.Add(WelcomeOutcome("Install the programs and keep your library selection."));
        }
        var libraryAction = Buttons(welcomeManager);
        libraryAction.Margin = new Padding(0, 10, 0, 0);
        taskPage.Controls.Add(libraryAction);
        taskPage.Controls.Add(requirementStatus);
        runtimeActions = Buttons(download, recheck);
        taskPage.Controls.Add(runtimeActions);
        BuildLicensePage();

        BuildSoundPages();

        var location = pages[(int)Step.Destination];
        location.Controls.Add(LabelFor("Setup creates a library subfolder inside your chosen destination."));
        location.Controls.Add(FolderRow(destination, "Change folder…", () => destinationChosen = true));
        location.Controls.Add(Buttons(advanced));
        advancedOptions.Controls.Add(freshCopy);
        advancedOptions.Controls.Add(keepWorking);
        workingPath = FolderRow(workingFolder, "Change working folder…");
        advancedOptions.Controls.Add(workingPath);
        location.Controls.Add(advancedOptions);
        review.ColumnStyles[0].Width = 31;
        review.ColumnStyles[1].Width = 69;
        BuildDeploymentPages();


        install.Click += async (_, _) => await StartTask(TaskKind.Install);
        prepare.Click += async (_, _) => await StartTask(TaskKind.Prepare);
        pluginOnly.Click += async (_, _) => await StartTask(TaskKind.PluginOnly);
        welcomeManager.Click += (_, _) => OpenLibraryManager();
        advanced.Click += (_, _) => { advancedExpanded = !advancedExpanded; UpdateActions(); };
        keepWorking.CheckedChanged += (_, _) => UpdateActions();
        recheck.Click += async (_, _) => await CheckRequirements();
        download.Click += (_, _) => OpenPath(download.Tag as string);
        next.Click += async (_, _) => await Advance();
        back.Click += (_, _) => GoBack();
        cancel.Click += (_, _) => Close();
        CancelButton = cancel;
        FormClosing += (_, args) => args.Cancel = busy;
        TrackButtonStates(this);
        ApplyAppearance();
        FitInstrumentCase();
        ShowStep(Step.Task);
        Load += (_, _) =>
        {
            if (preview is null) FitInitialWindow();
        };
        Shown += async (_, _) =>
        {
            if (preview is not null) await Rehearse();
            else
            {
                FitIntoScreen();
                await CheckRequirements();
            }
        };
    }

    protected override bool ShowWithoutActivation => preview is not null;

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            DisposeSoundPages();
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
    private static Button WelcomeAction(string emoji, string caption)
    {
        var button = ButtonFor($"{emoji}  {caption}");
        button.AccessibleName = caption;
        return button;
    }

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
        heading.Visible = page != Step.License;
        heading.Text = page switch
        {
            Step.Task => $"ROMnézia QnD {targetVersion}",
            Step.License => "License and notices",
            Step.Sources => "Find your original sound files",
            Step.Method => "Choose a sound method",
            Step.Warhol => "Audio-Warhol",
            Step.Noise => "Create starting noise",
            Step.Destination => "Choose where to save the library",
            Step.Review when NeedsRecovery => $"Update QnD to {targetVersion}",
            Step.Review => "Review and start",
            Step.Working => "Setup progress",
            Step.Complete => "Back up your library",
            _ => "Setup complete"
        };
        for (var i = 0; i < pages.Length; ++i)
            pages[i].Parent!.Visible = i == (int)page;
        setupActivity.MarqueeAnimationSpeed = page == Step.Working && preview is null ? 25 : 0;
        if (page == Step.Review) BuildReview();
        if (page == Step.License) FitLicensePage();
        UpdateActions();
        if (page == Step.Sources) (completeSources ? next : files).Focus();
        else if (page == Step.Method) (audioWarhol.Checked ? audioWarhol : standard).Focus();
        else if (page == Step.Warhol) warholDetail.Focus();
        else if (page == Step.Noise)
        {
            generateNoise.Focus();
            _ = PrepareSynthesisAuditions();
        }
        else if (page == Step.Review && !next.Enabled && locateRecovery.CanSelect) locateRecovery.Focus();
        else if (next.Enabled && next.Visible) next.Focus();
        else if (page == Step.Task) install.Focus();
    }

    private void SetStatus(string message)
    {
        status.Text = message;
        status.Visible = message.Length != 0;
    }

    private void UpdateActions()
    {
        UpdateProgressGuide();
        UpdateReviewActions();
        install.Enabled = prepare.Enabled = pluginOnly.Enabled = welcomeManager.Enabled = runtimeReady && !busy;
        chooseSource.Enabled = checkBeside.Enabled = files.Enabled = !busy;
        welcomeLicenses.Visible = step == Step.Task;
        welcomeLicenses.Enabled = !busy;
        runtimeActions.Visible = !runtimeReady && !busy;
        recheck.Enabled = !busy;
        download.Enabled = !busy && download.Tag is string;
        UpdateSoundActions();
        advanced.Text = advancedExpanded ? "Hide advanced options" : "Advanced options…";
        advancedOptions.Visible = advancedExpanded;
        workingPath.Visible = keepWorking.Checked;
        next.Text = step switch
        {
            Step.License => "Continue",
            Step.Sources => "Choose sound method",
            Step.Method when audioWarhol.Checked => "Set up Audio-Warhol",
            Step.Method or Step.Warhol => "Create starting noise",
            Step.Noise => "Choose library location",
            Step.Destination => "Review setup",
            Step.Review when retryLibrary is not null => "Retry library selection",
            Step.Review when task == TaskKind.Prepare => "Prepare library",
            Step.Review when task == TaskKind.PluginOnly && NeedsRecovery => "Update QnD",
            Step.Review when task == TaskKind.PluginOnly => "Install QnD",
            Step.Review when NeedsRecovery => "Prepare and update",
            Step.Review => "Prepare and install",
            Step.Complete => "Continue",
            Step.Finish => "Finish",
            _ => ""
        };
        next.Visible = step is >= Step.License and <= Step.Review or Step.Complete or Step.Finish;
        next.Enabled = !busy && step switch
        {
            Step.Sources => completeSources,
            Step.Method => standard.Checked || audioWarhol.Checked,
            Step.Warhol => WarholTechniques != 0,
            Step.Noise => seed.HasValue,
            Step.Review => retryLibrary is not null || ReviewCanStart,
            Step.License or Step.Destination or Step.Complete or Step.Finish => true,
            _ => false
        };
        back.Visible = step is >= Step.License and <= Step.Review || step == Step.Finish && HasBackupPage;
        back.Enabled = back.Visible && !busy && retryLibrary is null;
        cancel.Visible = step is not (Step.Complete or Step.Finish);
        cancel.Enabled = !busy;
        StyleButton(next, primary: true);
        StyleButton(install, primary: true);
        StyleButton(files, primary: !completeSources);
        AcceptButton = step switch
        {
            Step.Task when runtimeReady => install,
            Step.Sources when !completeSources && !busy => files,
            Step.Review when !next.Enabled && locateRecovery.CanSelect => locateRecovery,
            _ when next.Enabled => next,
            _ => null
        };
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
            if (payloadManifest is null && !File.Exists(package))
                throw new FileNotFoundException("Use the complete QnD Setup executable.");
            if (payloadManifest is not null)
                legacyInstall = (await Run(["installation-state"])).GetProperty("legacy");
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
            ShowStep(task == TaskKind.Prepare ? Step.Sources : Step.License);
        }
        catch (Exception error) { SetStatus(error.Message); }
        finally
        {
            busy = false;
            UpdateActions();
        }
        if (step == Step.Sources) await InspectInitialSources();
    }

    private async Task InspectInitialSources()
    {
        if (preview is null && sourcePath.TextLength == 0 && options.TryGetValue("--source-folder", out var folder))
        {
            sourcePath.Text = folder;
            await Inspect();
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
        var args = new List<string> { "library", arguments[0], destination.Text };
        AddMsiForEarlierPackage(args);
        args.AddRange(arguments.Skip(1));
        if (complete) args.Add("--complete-library");
        AddRehearsalProfile(args);
        return Run(args);
    }

    private void OpenLibraryManager()
    {
        using var dialog = new LibraryManager(args => RunLibrary(args), UseSystemColors, previewLayoutScale, artworkIsCompact == true);
        dialog.ShowDialog(this);
    }

    private async Task ShowRequiredFiles()
    {
        try
        {
            if (sourceReport.ValueKind != JsonValueKind.Object)
            {
                busy = true;
                UpdateActions();
                var arguments = new List<string> { "inspect", sourceBeside, "--requirements-only" };
                AddMsiForEarlierPackage(arguments);
                sourceReport = await Run(arguments);
            }
            using var dialog = CreateRequiredFilesDialog(sourceReport);
            dialog.ShowDialog(this);
        }
        catch (Exception error) { SetStatus(error.Message); }
        finally
        {
            busy = false;
            UpdateActions();
        }
    }

    private void GoBack() => ShowStep(step switch
    {
        Step.Sources when task == TaskKind.Prepare => Step.Task,
        Step.Noise when !audioWarhol.Checked => Step.Method,
        Step.Review when task == TaskKind.PluginOnly => Step.License,
        _ => step - 1
    });

    private async Task Advance()
    {
        if (busy || !next.Enabled) return;
        switch (step)
        {
            case Step.License:
                ShowStep(task == TaskKind.PluginOnly ? Step.Review : Step.Sources);
                if (step == Step.Sources) await InspectInitialSources();
                break;
            case Step.Sources: ShowStep(Step.Method); break;
            case Step.Method: ShowStep(audioWarhol.Checked ? Step.Warhol : Step.Noise); break;
            case Step.Warhol: ShowStep(Step.Noise); break;
            case Step.Noise: ShowStep(Step.Destination); break;
            case Step.Destination:
                busy = true;
                UpdateActions();
                SetStatus("");
                try
                {
                    SetStatus("Checking the library destination…");
                    var args = new List<string> { "validate-folders", destination.Text, "--source-folder", sourcePath.Text };
                    AppendLibraryRecipe(args);
                    await Run(args);
                    ShowStep(Step.Review);
                }
                catch (RunnerFailure error) when (StringProperty(error.Result, "status") == "needs_media")
                {
                    ShowSourceResults(error.Result);
                    ShowStep(Step.Sources);
                    SetStatus("The source files changed. Check the affected banks and scan again.");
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
            case Step.Complete: ShowFinishPage(); break;
            case Step.Finish: FinishWizard(); break;
        }
    }

    private void AddMsiForEarlierPackage(List<string> arguments)
    {
        if (payloadManifest is null) arguments.AddRange(["--msi", package]);
    }

    private async Task Commit()
    {
        var retry = retryLibrary;
        var args = new List<string>();
        string? recovery = null;
        if (retry is null && payloadManifest is not null && task != TaskKind.Prepare)
        {
            if (rehearsal is not null)
            {
                SetStatus("This review cannot install programs on this computer.");
                return;
            }
            busy = true;
            UpdateActions();
            try { recovery = await ConfirmReviewedRecovery(); }
            catch (Exception error) { SetStatus(error.Message); }
            finally
            {
                busy = false;
                UpdateActions();
            }
            if (recovery is null) return;
        }
        if (task == TaskKind.Prepare)
        {
            args.AddRange(["prepare-and-select", sourcePath.Text, destination.Text]);
            AddMsiForEarlierPackage(args);
            AddRehearsalProfile(args, useInstalledFixture: true);
        }
        else
        {
            if (payloadManifest is not null)
            {
                args.AddRange(["deploy", destination.Text]);
                if (!string.IsNullOrEmpty(recovery)) args.AddRange(["--legacy-recovery", recovery]);
            }
            else args.AddRange([rehearsal is null ? "install" : "extract", package, destination.Text]);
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
            AppendLibraryRecipe(args);
        }
        busy = true;
        progressSeen.Clear();
        ShowStep(Step.Working);
        ShowProgress(retry is not null ? "select-library" : task == TaskKind.PluginOnly ? "install-programs" : "check-inputs");
        try
        {
            if (preview is not null) CapturePage("working");
            if (retry is not null)
            {
                await RunLibrary(["restore", "--package", retry], complete: true);
                retryLibrary = null;
                await CompleteSetup(retry, reboot: false);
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
            await CompleteSetup(folder, reboot);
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

    private async Task<JsonElement> Run(IEnumerable<string> arguments, Action<string>? reportProgress = null)
    {
        if (!File.Exists(python)) throw new FileNotFoundException("The Setup preparation runtime could not be found.");
        if (!File.Exists(runner)) throw new FileNotFoundException("The Setup preparation files could not be found.");
        var info = new ProcessStartInfo(python)
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
        };
        foreach (var argument in new[] { "-I", "-B", "-X", "utf8", runner }) info.ArgumentList.Add(argument);
        if (payloadManifest is not null)
        {
            info.ArgumentList.Add("--payload-manifest");
            info.ArgumentList.Add(payloadManifest);
        }
        foreach (var argument in arguments) info.ArgumentList.Add(argument);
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
            ShowStep(Step.Task);
            CapturePage("start");
            if (options.ContainsKey("--preview-polish")) CaptureLibraryManagerFixture();
            if (options.ContainsKey("--preview-license-only"))
            {
                await RehearseLicense();
                return;
            }
            var intended = options.GetValueOrDefault("--preview-task") switch
            {
                "prepare" => TaskKind.Prepare, "plugin-only" => TaskKind.PluginOnly, _ => TaskKind.Install
            };
            await StartTask(intended);
            if (intended != TaskKind.Prepare)
            {
                Require(step == Step.License, status.Text);
                await Advance();
            }
            if (intended != TaskKind.PluginOnly)
            {
                Require(step == Step.Sources, status.Text);
                Require(AcceptButton == files && files.CanSelect && chooseSource.CanSelect,
                    "Original files must lead with View required files and keep the folder picker available.");
                CapturePage("source-files");
                if (options.ContainsKey("--preview-polish")) await CaptureOriginalFileReferences();
                if (!options.TryGetValue("--source-folder", out var folder)) return;
                sourcePath.Text = folder;
                await Inspect();
                CapturePage("source-checked");
                if (options.ContainsKey("--preview-polish")) CaptureRequiredFilesFixture();
                if (!completeSources)
                {
                    Require(!next.Enabled, "Incomplete sources enabled continuation.");
                    return;
                }
                Require(AcceptButton == next && next.CanSelect &&
                    chooseSource.AccessibilityObject.Name?.Contains("original files folder", StringComparison.Ordinal) == true,
                    "Source actions must expose their names and support keyboard navigation.");
                Require(ProcessDialogKey(Keys.Enter) && step == Step.Method, "Enter did not advance the source page.");
                CapturePage("sound-method");
                Require(standard.Checked && approximate.Checked && fit.Text == "0.999" && next.Enabled
                        && next.Text == "Create starting noise",
                    "Sound method should be ready for Approximation at 0.999 Fit.");
                RequirePreviewStep(2, 5, "Sound method");
                Require(standard.CanSelect && audioWarhol.CanSelect && soundMethodInfo.CanSelect && methodAdvanced.CanSelect
                        && !fit.CanSelect
                        && !approximate.CanSelect && !residual.CanSelect && LibraryOutput == "approximation",
                    "The method choices and help must be reachable, with Fit and Audio-Warhol options hidden.");
                methodAdvanced.PerformClick();
                Require(fit.CanSelect, "Advanced options did not expose Fit.");
                CapturePage("sound-method-advanced");
                methodAdvanced.PerformClick();
                Require(!fit.CanSelect, "Advanced options did not hide Fit.");
                if (options.ContainsKey("--preview-polish"))
                {
                    using var info = CreateSoundMethodInfo();
                    CapturePolishDialog(info, "sound-method-info", capture => info.Shown += (_, _) => capture());
                }
                var useWarhol = options.GetValueOrDefault("--preview-synthesis") == "audio-warhol";
                if (useWarhol)
                {
                    SelectSynthesis(useWarhol: true);
                    audioWarhol.Focus();
                    Require(next.Text == "Set up Audio-Warhol" && !residual.CanSelect, "The method page must link to Audio-Warhol setup.");
                    RequirePreviewStep(2, 6, "Sound method");
                    CapturePage("sound-method-warhol-selected");
                    Require(AcceptButton == next && ProcessDialogKey(Keys.Enter) && step == Step.Warhol,
                        "Enter did not open the separate Audio-Warhol page.");
                    RequirePreviewStep(3, 6, "Audio-Warhol");
                    Require(approximate.CanSelect && residual.CanSelect && WarholTechniques == 7
                            && !warholStrength.Visible && WarholStrength == "medium" && LibraryOutput == "approximation"
                            && next.Enabled && next.Text == "Create starting noise",
                        "Audio-Warhol should start with every technique and Fitted sound selected, with strength on the preview page.");
                    CapturePage("audio-warhol-method");
                    string[] techniqueCaptures = ["audio-warhol-detail-info", "audio-warhol-ink-info", "audio-warhol-short-fit-info"];
                    for (var i = 0; i < techniqueCaptures.Length; ++i)
                    {
                        Require(warholHelp[i].CanSelect, "Technique help must be keyboard-reachable.");
                        if (!options.ContainsKey("--preview-polish")) continue;
                        CaptureTechniqueHelp(warholHelp[i], techniqueCaptures[i]);
                    }
                    warholDetail.Checked = warholInk.Checked = false;
                    warholShortFit.Checked = false;
                    Require(WarholTechniques == 4 && next.Enabled, "Keep the last Audio-Warhol technique selected.");
                    CapturePage("audio-warhol-minimum");
                    GoBack();
                    Require(step == Step.Method && next.Enabled, "Audio-Warhol must allow returning to the method page.");
                    await Advance();
                    Require(step == Step.Warhol && WarholTechniques == 4 && next.Enabled,
                        "The technique choices must survive returning from Sound method.");
                    warholDetail.Checked = warholInk.Checked = warholShortFit.Checked = true;
                    SelectMethod(useResidual: true);
                    Require(LibraryOutput == "residual", "Audio-Warhol must allow Residual.");
                    residual.Focus();
                    CapturePage("audio-warhol-residual");
                    SelectMethod(options.GetValueOrDefault("--preview-method") == "residual");
                }
                Require(AcceptButton == next && ProcessDialogKey(Keys.Enter), "Enter did not advance to Starting noise.");
                Require(step == Step.Noise && !next.Enabled && !auditionNoise.Enabled && !synthesisAuditions.Visible,
                    "Create starting noise before continuing.");
                RequirePreviewStep(useWarhol ? 4 : 3, useWarhol ? 6 : 5, "Starting noise");
                CapturePage("starting-noise");
                BeginNoiseHold(HoldInput.Keyboard);
                CancelNoiseHold();
                Require(!seed.HasValue && noiseProgress.Value == 0, "A short hold must not generate a seed.");
                BeginNoiseHold(HoldInput.Keyboard);
                await Task.Delay(300);
                Require(noiseProgress.Visible && noiseProgress.Value > 0, "The hold needs visible progress.");
                CapturePage("starting-noise-hold");
                var deadline = Stopwatch.StartNew();
                while (!seed.HasValue && deadline.Elapsed < TimeSpan.FromSeconds(10) && status.Text.Length == 0)
                    await Task.Delay(30);
                CancelNoiseHold();
                Require(seed.HasValue && next.Enabled && auditionNoise.Enabled && !noiseProgress.Visible
                        && auditionNoise.Text == "Hear your generated noise" && noiseStatus.Text.Contains(auditionNoise.Text),
                    "A generated seed must show Ready and explain how to hear it. " + status.Text);
                File.WriteAllText(Path.Combine(preview!, "seed.txt"), seed!.Value.ToString(CultureInfo.InvariantCulture));
                File.WriteAllBytes(Path.Combine(preview!, "starting-noise.wav"), noiseWave!.ToArray());
                CapturePage("noise-ready");
                var rememberedSeed = seed;
                async Task RequireSoundPreview()
                {
                    var clock = Stopwatch.StartNew();
                    while (synthesisClips is null && auditionError is null && clock.Elapsed < TimeSpan.FromSeconds(15))
                        await Task.Delay(30);
                    Require(synthesisClips is not null && synthesisAuditions.Visible && auditionButtons["Standard"].Enabled,
                        auditionError ?? "Setup did not prepare the sound preview automatically.");
                }

                var readiness = new Dictionary<string, long>();
                for (var index = 0; index < AuditionTones.Length; ++index)
                {
                    var clock = Stopwatch.StartNew();
                    auditionTone.SelectedIndex = index;
                    await RequireSoundPreview();
                    readiness[AuditionTones[index].Id] = clock.ElapsedMilliseconds;
                    Require(synthesisClips!.Count == (useWarhol ? 4 : 1), "Unexpected preview variants.");
                    foreach (var (name, clip) in synthesisClips!)
                        File.WriteAllBytes(Path.Combine(preview!, $"synthesis-{AuditionTones[index].Id}-{name.ToLowerInvariant()}.wav"), clip);
                }
                File.WriteAllText(Path.Combine(preview!, "synthesis-readiness-ms.json"), JsonSerializer.Serialize(readiness));
                auditionTone.SelectedIndex = 1;
                CapturePage("synthesis-ready");
                Require(warholStrength.CanSelect == useWarhol, "The preview should offer a strength selector only for Audio-Warhol.");
                if (useWarhol)
                {
                    Require(WarholStrength == "medium", "Medium must remain the default before auditioning.");
                    auditionButtons["Collapse"].PerformClick();
                    Require(WarholStrength == "collapse", "Auditioning Collapse must select it for the library.");
                    auditionButtons["Collapse"].PerformClick();
                    Require(WarholStrength == "collapse" && playingAudition == "Collapse" && next.Enabled,
                        "The selected strength must still be playable, with the next step available.");
                    CapturePage("synthesis-audition");
                    auditionButtons["Standard"].PerformClick();
                    Require(WarholStrength == "collapse" && audioWarhol.Checked,
                        "Standard must remain a comparison reference.");
                    var readyClips = synthesisClips;
                    warholStrength.SelectedIndex = 0;
                    List<string> recipe = [];
                    AppendLibraryRecipe(recipe);
                    var strengthArgument = recipe.IndexOf("--audio-warhol-strength");
                    Require(strengthArgument >= 0 && recipe[strengthArgument + 1] == "light" && synthesisClips == readyClips,
                        "The strength picker must choose the generated library recipe without clearing the previews.");
                    warholStrength.SelectedIndex = 2;
                    GoBack();
                    Require(step == Step.Warhol && seed == rememberedSeed, "Back from Starting noise must retain the seed and return to Audio-Warhol.");
                    var useResidual = residual.Checked;
                    SelectMethod(!useResidual);
                    Require(synthesisClips is null && seed == rememberedSeed, "Changing output should clear only the synthesis comparison.");
                    SelectMethod(useResidual);
                    warholInk.Checked = false;
                    GoBack();
                    Require(step == Step.Method, "Back from Audio-Warhol must return to Sound method.");
                    var previousFit = fit.SelectedIndex;
                    fit.SelectedItem = "0.99";
                    SelectSynthesis(useWarhol: false);
                    Require(LibraryOutput == "approximation" && !residual.CanSelect,
                        "A previous Audio-Warhol Residual choice must not affect Approximation.");
                    await Advance();
                    Require(step == Step.Noise && seed == rememberedSeed && fit.Text == "0.99", "The short route lost the seed or Fit.");
                    RequirePreviewStep(3, 5, "Starting noise");
                    GoBack();
                    Require(step == Step.Method, "Back from Starting noise must skip Audio-Warhol on the short route.");
                    SelectSynthesis(useWarhol: true);
                    await Advance();
                    Require(step == Step.Warhol && WarholTechniques == 5 && residual.Checked == useResidual
                            && WarholStrength == "collapse" && fit.Text == "0.99" && seed == rememberedSeed,
                        "Switching routes must preserve Audio-Warhol choices, Fit, and seed.");
                    warholInk.Checked = true;
                    fit.SelectedIndex = previousFit;
                    await Advance();
                    await RequireSoundPreview();
                    Require(step == Step.Noise && WarholStrength == "collapse",
                        "The comparison should be available again with the previously selected strength.");
                    auditionTone.SelectedIndex = 2;
                    await RequireSoundPreview();
                    Require(WarholStrength == "collapse", "Changing the preview sound must keep the strength.");
                    auditionButtons["Light"].PerformClick();
                    stopAudition.PerformClick();
                    Require(next.Enabled && next.Text == "Choose library location" && WarholStrength == "light",
                        "After auditioning a strength, the user must be able to choose a library location straight away.");
                    CapturePage("synthesis-selected");
                }
                else
                {
                    GoBack();
                    Require(step == Step.Method && seed == rememberedSeed, "Back on the short route must return to Sound method and retain the seed.");
                    await Advance();
                    Require(step == Step.Noise && next.Enabled, "The short route should reuse its starting noise.");
                }
                await Advance();
                Require(step == Step.Destination, status.Text);
                CapturePage("library-location");
                if (options.TryGetValue("--preview-unwritable-folder", out var unwritable))
                {
                    var chosen = destination.Text;
                    destination.Text = unwritable;
                    await Advance();
                    Require(step == Step.Destination && status.Text.Length != 0, "An unwritable destination reached Review.");
                    CapturePage("library-location-blocked");
                    destination.Text = chosen;
                }
                await Advance();
            }
            Require(step == Step.Review, status.Text);
            if (intended != TaskKind.PluginOnly && audioWarhol.Checked)
            {
                List<string> recipe = [];
                AppendLibraryRecipe(recipe);
                var strengthArgument = recipe.IndexOf("--audio-warhol-strength");
                Require(review.Controls.Cast<Control>().Any(control => control.Text == "Audio-Warhol · Light")
                        && strengthArgument >= 0 && recipe[strengthArgument + 1] == "light",
                    "Review and the preparation recipe must use the last auditioned strength.");
            }
            CapturePage("review");
            if (options.ContainsKey("--preview-polish"))
                await CaptureReviewRecoveryFixture();
            if (options.ContainsKey("--capture-only"))
            {
                busy = true;
                try
                {
                    progressSeen.Clear();
                    ShowStep(Step.Working);
                    if (intended == TaskKind.Install)
                    {
                        ShowProgress("check-inputs");
                        ShowProgress("prepare-library");
                        ShowProgress("verify-library");
                    }
                    ShowProgress(intended == TaskKind.Prepare ? "prepare-library" : "install-programs");
                    CapturePage("installing");
                }
                finally { busy = false; }
                if (options.ContainsKey("--preview-polish")) await CaptureFinishFixtures();
                return;
            }
            await Advance();
            Require(step is Step.Complete or Step.Finish, status.Text);
            if (step == Step.Complete)
            {
                CapturePage("library-backup");
                await Advance();
            }
            Require(step == Step.Finish, "Setup must end on the final page.");
            CapturePage("finished");
        }
        catch (Exception error)
        {
            File.WriteAllText(Path.Combine(preview!, "preview-error.txt"), error.Message);
            Environment.ExitCode = 1;
        }
        finally { Close(); }
    }

    private void RequirePreviewStep(int number, int count, string name)
    {
        var expected = compactGuide.Visible
            ? compactGuide.Text == $"Step {number} of {count}  ·  {name}"
            : guide.Visible && stepLabels.Count(label => label.Visible) == count
                && stepLabels[number - 1].AccessibleName == $"Step {number} of {count}, {name}, current step";
        Require(expected, $"Expected {name} at step {number} of {count}.");
    }

    private void CaptureTechniqueHelp(Button trigger, string name)
    {
        const int keyDownMessage = 0x0100;
        Exception? failure = null;
        var closedByEscape = false;
        using var capture = new System.Windows.Forms.Timer { Interval = 25 };
        capture.Tick += (_, _) =>
        {
            var modal = Application.OpenForms.Cast<Form>().FirstOrDefault(form => form.Modal);
            if (modal is null) return;
            capture.Stop();
            try
            {
                Require(modal is SoundInfoDialog, "Technique help must open its explanation.");
                modal.PerformLayout();
                using var bitmap = new Bitmap(modal.Width, modal.Height);
                modal.DrawToBitmap(bitmap, new Rectangle(Point.Empty, modal.Size));
                bitmap.Save(Path.Combine(preview!, name + ".png"));
                var escape = Message.Create(modal.Handle, keyDownMessage, (nint)Keys.Escape, 0);
                closedByEscape = modal.PreProcessMessage(ref escape) && modal.DialogResult == DialogResult.Cancel;
            }
            catch (Exception error) { failure = error; }
            finally { if (!closedByEscape) modal.Close(); }
        };
        Require(trigger.Focus(), "Technique help must accept keyboard focus.");
        capture.Start();
        trigger.PerformClick();
        capture.Stop();
        if (failure is not null) throw new InvalidOperationException($"Could not capture {name}.", failure);
        Require(closedByEscape && trigger.Focused, "Escape must close technique help and return focus to its button.");
    }

    private static void Require(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message.Length == 0 ? "Unexpected Setup page." : message);
    }

    private void ScalePreview()
    {
        var scale = options.GetValueOrDefault("--preview-scale") ?? "100";
        var dpi = int.Parse(scale, CultureInfo.InvariantCulture) * .96f;
        previewLayoutScale = dpi / 96f;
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
        var bounds = options.ContainsKey("--preview-compact") ? CompactSize : RoomySize;
        ClientSize = new Size((int)(bounds.Width * previewLayoutScale), (int)(bounds.Height * previewLayoutScale));
        FitInstrumentCase();
        ApplyAppearance();
    }

    private void CapturePage(string name)
    {
        PerformLayout();
        formSurface.PerformLayout();
        heading.Refresh();
        Require((step == Step.License ? licenseHeading.Visible : heading.Visible) && content.Height > 40 && footer is { Visible: true, Height: > 20 },
            "The page heading, content, or navigation footer fell outside the layout.");
        using var bitmap = new Bitmap(ClientSize.Width, ClientSize.Height);
        Controls[0].DrawToBitmap(bitmap, new Rectangle(Point.Empty, ClientSize));
        bitmap.Save(Path.Combine(preview!, name + ".png"));
    }
}
