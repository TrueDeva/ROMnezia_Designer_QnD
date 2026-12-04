using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text.Json;

namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    private readonly TableLayoutPanel reviewActionBar = Page();
    private readonly Label upgradeHint = LabelFor("");
    private readonly Button locateRecovery = ButtonFor("Locate original installer…");
    private readonly Label finishBackupHeading = LabelFor("Very important note for your future self");
    private readonly Label[] backupActions =
    [
        LabelFor("•  Back up your library and its preparation receipt."),
        LabelFor("•  Use this exact library when reopening a project."),
        LabelFor("•  Keep this installer with your library and its receipts."),
    ];
    private readonly Label finishBackup = LabelFor("The library-receipt.json file records how you made these sounds.");
    private readonly Label finishRecall = LabelFor("A fresh noise seed can change the sounds even with the same settings.");
    private readonly Label finishLibrary = LabelFor("");
    private readonly TableLayoutPanel finishLibraryPath = Page(2);
    private readonly Button copyLibraryPath = new()
    {
        Text = "⧉", AccessibleName = "Copy library path to clipboard", Size = new Size(36, 30)
    };
    private readonly CheckBox backupConfirmed = CheckFor("I’ve backed up this library");
    private readonly CheckBox startStandalone = CheckFor("Start Standalone");
    private readonly Label finishLaunchHint = LabelFor("Confirm your backup on the previous page to start Standalone from Setup.");
    private readonly LinkLabel starRepository = new()
    {
        Text = "Star ROMnézia on GitHub", Tag = "https://github.com/TrueDeva/ROMnezia",
        AutoSize = true, Margin = new Padding(4, 6, 4, 6)
    };
    private readonly HashSet<string> progressSeen = [];
    private readonly string targetVersion;
    private string? manualRecoveryPath;
    private string? manualRecoveryProduct;
    private bool finishNeedsRestart, standaloneAvailable;

    private bool HasBackupPage { get; set; }
    private bool CanStartStandalone => standaloneAvailable && (!HasBackupPage || backupConfirmed.Checked);
    private static string StandalonePath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
        "Gehenna2035", "ROMneziaQnD", "ROMneziaDesignerQnD.exe");

    private bool NeedsRecovery => task != TaskKind.Prepare && payloadManifest is not null
                                  && StringProperty(legacyInstall, "version") is not null;
    private string? AutomaticRecoveryPath => StringProperty(legacyInstall, "recoveryPath");
    private string? ReviewedRecoveryPath => AutomaticRecoveryPath
        ?? (manualRecoveryProduct == StringProperty(legacyInstall, "productCode") ? manualRecoveryPath : null);
    private bool ReviewCanStart => !NeedsRecovery || ReviewedRecoveryPath is not null;

    private static Label WelcomeOutcome(string text)
    {
        var label = LabelFor(text);
        label.Margin = new Padding(14, 0, 4, 8);
        return label;
    }

    private void BuildDeploymentPages()
    {
        review.ColumnStyles[0].Width = 32;
        review.ColumnStyles[1].Width = 68;
        pages[(int)Step.Review].Controls.Add(review);
        reviewActionBar.Visible = false;
        reviewActionBar.Margin = new Padding(0, 8, 0, 0);
        reviewActionBar.Controls.Add(upgradeHint);
        reviewActionBar.Controls.Add(Buttons(locateRecovery));
        reviewActionBar.ClientSizeChanged += (_, _) =>
            upgradeHint.MaximumSize = new Size(Math.Max(1, reviewActionBar.ClientSize.Width - 12), 0);
        locateRecovery.Click += async (_, _) => await ChooseRecovery();

        var work = pages[(int)Step.Working];
        work.Controls.Add(progress);
        work.Controls.Add(setupActivity);
        foreach (var phase in phaseLabels) work.Controls.Add(phase);

        var backup = pages[(int)Step.Complete];
        backup.Controls.Add(outcome, 0, 0);
        finishBackupHeading.Margin = new Padding(4, 8, 4, 4);
        finishBackupHeading.Padding = new Padding(6, 4, 6, 4);
        backup.Controls.Add(finishBackupHeading, 0, 1);
        Label[] explanations = [finishBackup, finishRecall,
            LabelFor("Assume future plug-in versions may be incompatible with your existing projects.")];
        for (var i = 0; i < backupActions.Length; ++i)
        {
            backupActions[i].Margin = new Padding(4, 2, 4, 0);
            explanations[i].Margin = new Padding(16, 0, 4, 2);
            backup.Controls.Add(backupActions[i], 0, 2 + i * 2);
            backup.Controls.Add(explanations[i], 0, 3 + i * 2);
        }
        backup.Controls.Add(finishLibrary, 0, 8);

        finishLibraryPath.ColumnStyles[0].Width = 100;
        finishLibraryPath.ColumnStyles[1].SizeType = SizeType.AutoSize;
        preparedPath.Dock = DockStyle.Fill;
        copyLibraryPath.Anchor = AnchorStyles.Left;
        finishLibraryPath.Controls.Add(preparedPath, 0, 0);
        finishLibraryPath.Controls.Add(copyLibraryPath, 1, 0);
        backup.Controls.Add(finishLibraryPath, 0, 9);
        backup.Controls.Add(Buttons(open), 0, 10);
        backup.Controls.Add(backupConfirmed, 0, 11);
        var copyTip = new ToolTip();
        copyTip.SetToolTip(copyLibraryPath, copyLibraryPath.AccessibleName);
        copyLibraryPath.Disposed += (_, _) => copyTip.Dispose();
        copyLibraryPath.Click += (_, _) => CopyLibraryPath(Clipboard.SetText);
        open.Click += (_, _) => OpenPath(preparedPath.Text);

        var finish = pages[(int)Step.Finish];
        var intro = LabelFor("I built ROMnézia as a historically inspired ROMpler. Play it straight as a vanilla MIDI tone generator, "
            + "or use the onboard effects to make lush pads.");
        intro.Margin = new Padding(4, 10, 4, 4);
        finish.Controls.Add(intro, 0, 3);
        finish.Controls.Add(LabelFor("I can’t wait to hear how you misuse it."), 0, 4);
        var checklist = LabelFor("Start simple\n"
            + "•  Explore.\n"
            + "•  Layer or compare.\n"
            + "•  Render your music to disk early.\n"
            + "•  Have fun making music and creating memories!");
        checklist.Margin = new Padding(4, 10, 4, 8);
        finish.Controls.Add(checklist, 0, 5);
        finish.Controls.Add(starRepository, 0, 6);
        starRepository.TabIndex = 7;
        startStandalone.Margin = new Padding(4, 14, 4, 4);
        finish.Controls.Add(startStandalone, 0, 7);
        finish.Controls.Add(finishLaunchHint, 0, 8);
        starRepository.LinkClicked += (_, _) => OpenPath((string?)starRepository.Tag);
    }

    private void UpdateReviewActions()
    {
        reviewActionBar.Visible = step == Step.Review && task != TaskKind.Prepare && retryLibrary is null;
        locateRecovery.Visible = NeedsRecovery && !ReviewCanStart;
        locateRecovery.Enabled = !busy;
        upgradeHint.Text = NeedsRecovery && !ReviewCanStart
            ? "Setup needs the earlier installer so it can restore QnD if the update fails."
            : "Windows will ask for administrator approval when program installation begins.";
        upgradeHint.Font = emphasis;
        upgradeHint.Padding = new Padding(6, 4, 6, 4);
        upgradeHint.BackColor = UseSystemColors ? SystemColors.Window : SelectedPaper;
    }

    private void BuildReview()
    {
        review.SuspendLayout();
        while (review.Controls.Count > 0) review.Controls[0].Dispose();
        review.RowCount = 0;
        ReviewSection("Sound library");
        if (task == TaskKind.PluginOnly)
            ReviewRow("Selection", "Keep the current library selection.");
        else
        {
            ReviewRow("Original files", sourcePath.Text, path: true);
            ReviewRow("Banks", "All six verified sound banks");
            var synthesis = audioWarhol.Checked ? $"Audio-Warhol · {warholStrength.Text}" : "Approximation";
            ReviewRow("Synthesis", synthesis);
            if (audioWarhol.Checked)
                ReviewRow("Techniques", string.Join(", ", new[] { warholDetail, warholInk, warholShortFit }
                    .Where(technique => technique.Checked).Select(technique => technique.Text)));
            ReviewRow("Output", $"{(LibraryOutput == "residual" ? residual.Text : approximate.Text)} · Fit {fit.Text}");
            ReviewRow("Noise seed", seed!.Value.ToString(CultureInfo.InvariantCulture));
            ReviewRow("Destination", destination.Text, path: true);
            if (keepWorking.Checked) ReviewRow("Working waveforms", workingFolder.Text, path: true);
            if (freshCopy.Checked) ReviewRow("Earlier libraries", "Keep earlier packages and prepare a fresh copy.");
        }
        if (task != TaskKind.Prepare)
        {
            ReviewSection("Programs");
            ReviewRow("Standalone", "ROMnézia QnD in the Start menu");
            ReviewRow("VST3 folder", Path.Combine(Environment.GetFolderPath(
                Environment.SpecialFolder.CommonProgramFiles), "VST3"), path: true);
        }
        if (NeedsRecovery)
        {
            ReviewSection("Upgrade");
            ReviewRow("Installed version", $"Replace QnD {StringProperty(legacyInstall, "version")} and keep your saved presets.");
        }
        review.ResumeLayout();
    }

    private void ReviewSection(string name)
    {
        var heading = LabelFor(name);
        heading.Font = emphasis;
        heading.Margin = new Padding(4, review.RowCount == 0 ? 0 : 12, 4, 4);
        heading.BackColor = UseSystemColors ? SystemColors.Window : SelectedPaper;
        heading.Padding = new Padding(6, 3, 6, 3);
        review.Controls.Add(heading, 0, review.RowCount++);
        review.SetColumnSpan(heading, 2);
    }

    private void ReviewRow(string name, string value, bool path = false)
    {
        var title = LabelFor(name);
        Control detail = path ? PathDisplay(name) : LabelFor(value);
        detail.Text = value;
        if (detail is TextBox) detail.BackColor = UseSystemColors ? SystemColors.Window : FieldPaper;
        if (detail is Label label)
        {
            void Fit() => label.MaximumSize = new Size(Math.Max(1, (int)(review.Width * .68) - 12), 0);
            label.SizeChanged += (_, _) => Fit();
            Fit();
        }
        var index = review.RowCount++;
        review.Controls.Add(title, 0, index);
        review.Controls.Add(detail, 1, index);
    }

    private void AppendLibraryRecipe(List<string> arguments)
    {
        arguments.AddRange(["--mode", LibraryOutput, "--fit", fit.Text,
            "--seed", seed!.Value.ToString(CultureInfo.InvariantCulture)]);
        if (audioWarhol.Checked)
            arguments.AddRange(["--audio-warhol-techniques", WarholTechniques.ToString(CultureInfo.InvariantCulture),
                "--audio-warhol-strength", WarholStrength]);
        if (freshCopy.Checked) arguments.Add("--fresh-copy");
        if (keepWorking.Checked) arguments.AddRange(["--provenance-parent", workingFolder.Text]);
    }

    private async Task ChooseRecovery()
    {
        if (busy || !NeedsRecovery) return;
        using var picker = new OpenFileDialog
        {
            Title = $"Find the original QnD {StringProperty(legacyInstall, "version")} installer",
            Filter = "Windows Installer package (*.msi)|*.msi",
            CheckFileExists = true
        };
        var source = StringProperty(legacyInstall, "source");
        if (Directory.Exists(source)) picker.InitialDirectory = source;
        if (picker.ShowDialog(this) != DialogResult.OK) return;
        await ValidateReviewedRecovery(picker.FileName);
    }

    private async Task ValidateReviewedRecovery(string file)
    {
        busy = true;
        SetStatus("Verifying the original installer…");
        UpdateActions();
        try
        {
            await Run(["validate-recovery", file]);
            manualRecoveryPath = file;
            manualRecoveryProduct = StringProperty(legacyInstall, "productCode");
            BuildReview();
            SetStatus("");
        }
        catch (Exception error) { SetStatus(error.Message); }
        finally
        {
            busy = false;
            UpdateActions();
            if (next.Enabled) next.Focus();
        }
    }

    private async Task<string?> ConfirmReviewedRecovery()
    {
        var state = await Run(["installation-state"]);
        legacyInstall = state.GetProperty("legacy");
        BuildReview();
        if (!NeedsRecovery) return "";
        if (AutomaticRecoveryPath is { } automatic) return automatic;
        if (ReviewedRecoveryPath is not { } selected)
        {
            SetStatus("Setup couldn’t find a verified recovery copy for the installed version.");
            return null;
        }
        try
        {
            await Run(["validate-recovery", selected]);
            return selected;
        }
        catch
        {
            manualRecoveryPath = null;
            manualRecoveryProduct = null;
            BuildReview();
            throw;
        }
    }

    private async Task CompleteSetup(string? selected, bool reboot)
    {
        var active = reboot ? null : selected;
        var activeKnown = true;
        if (active is null)
        {
            try { active = StringProperty(await RunLibrary(["active"]), "path"); }
            catch (Exception) { activeKnown = false; }
        }
        ShowCompletion(active, activeKnown, reboot);
    }

    private void ShowCompletion(string? active, bool activeKnown, bool reboot)
    {
        HasBackupPage = active is not null && !reboot && task != TaskKind.PluginOnly;
        finishNeedsRestart = reboot;
        standaloneAvailable = !reboot && (task != TaskKind.Prepare || File.Exists(StandalonePath));
        backupConfirmed.Checked = false;
        startStandalone.Checked = false;
        finishBackupHeading.Font = emphasis;
        foreach (var action in backupActions) action.Font = emphasis;
        ApplyCompletionAppearance();
        preparedPath.Text = active ?? "";
        finishLibraryPath.Visible = active is not null;
        outcome.Text = reboot ? "Restart Windows and rerun Setup to finish the upgrade."
            : task == TaskKind.Prepare ? "Library selected. Reopen QnD to load it."
            : "VST3 and Standalone installed.";
        finishLibrary.Text = HasBackupPage ? "Your library" : active is not null ? "Active sound library"
            : activeKnown ? "No active sound library is selected." : "Check the active library in Library Manager.";
        finishLibrary.Margin = new Padding(4, HasBackupPage ? 6 : 12, 4, 4);
        finishLibrary.Font = emphasis;

        var summary = pages[(int)(HasBackupPage ? Step.Complete : Step.Finish)];
        if (outcome.Parent != summary)
        {
            summary.Controls.Add(outcome, 0, 0);
            summary.Controls.Add(finishLibrary, 0, HasBackupPage ? 8 : 1);
            summary.Controls.Add(finishLibraryPath, 0, HasBackupPage ? 9 : 2);
        }
        if (HasBackupPage) ShowStep(Step.Complete);
        else ShowFinishPage();
    }

    private void ShowFinishPage()
    {
        startStandalone.Visible = standaloneAvailable;
        startStandalone.Enabled = CanStartStandalone;
        if (!CanStartStandalone) startStandalone.Checked = false;
        finishLaunchHint.Visible = standaloneAvailable && !CanStartStandalone;
        ShowStep(Step.Finish);
        if (finishNeedsRestart) heading.Text = "Restart required";
    }

    private void FinishWizard()
    {
        if (step != Step.Finish) return;
        if (CanStartStandalone && startStandalone.Checked && preview is null && rehearsal is null)
        {
            try
            {
                using var process = Process.Start(new ProcessStartInfo(StandalonePath) { UseShellExecute = true });
            }
            catch (Exception error) when (error is Win32Exception or InvalidOperationException)
            {
                SetStatus("Couldn’t start Standalone. Try again or clear the checkbox to finish Setup.");
                return;
            }
        }
        Close();
    }

    private void CopyLibraryPath(Action<string> writeText)
    {
        if (preparedPath.TextLength == 0) return;
        try
        {
            writeText(preparedPath.Text);
            SetStatus("Library path copied.");
        }
        catch (ExternalException)
        {
            SetStatus("The clipboard is busy. Try copying again.");
        }
    }

    private void ApplyCompletionAppearance()
    {
        var scale = previewLayoutScale > 0 ? previewLayoutScale : DeviceDpi / 96f;
        copyLibraryPath.Size = new Size((int)Math.Round(36 * scale), (int)Math.Round(30 * scale));
        finishBackupHeading.BackColor = UseSystemColors ? SystemColors.Window : SelectedPaper;
        starRepository.LinkColor = UseSystemColors ? SystemColors.HotTrack : Primary;
        starRepository.ActiveLinkColor = UseSystemColors ? SystemColors.HotTrack : Ink;
        starRepository.VisitedLinkColor = starRepository.LinkColor;
    }

    private void ShowProgress(string code)
    {
        if (code == "extract-programs") code = "install-programs";
        var current = Array.FindIndex(ProgressStages, stage => stage.Code == code);
        if (current < 0) return;
        progressSeen.Add(code);
        progress.Text = ProgressStages[current].Title + "…";
        progress.Font = emphasis;
        for (var i = 0; i < phaseLabels.Length; ++i)
        {
            var applicable = retryLibrary is not null ? i == 4
                : task == TaskKind.PluginOnly ? i == 3 : task != TaskKind.Prepare || i != 3;
            var completed = i < current && progressSeen.Contains(ProgressStages[i].Code);
            var upcoming = i > current;
            var label = phaseLabels[i];
            label.Visible = applicable && (completed || upcoming);
            label.Text = (completed ? "✓  " : "·  ") + ProgressStages[i].Title;
            label.AccessibleName = (completed ? "Completed " : "Upcoming ") + ProgressStages[i].Title;
        }
    }
}
