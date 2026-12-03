using System.Text.Json;

namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    private void CaptureLibraryManagerFixture()
    {
        var assets = Path.Combine(rehearsal!, "library");
        var banks = Banks.Select(bank => bank.Name).ToArray();
        object Library(string folder, string mode, bool active, bool present) => new
        {
            path = Path.Combine(assets, folder), name = folder, banks, sounds = 649, mode,
            fit = "0.999", date = 1795824000, active, present
        };
        var current = Library("GM98-Approximation-0.999-544109a1", "approximation", true, true);
        var previous = Library("GM98-AudioWarhol-Residual-91879ae1", "residual", false, true);
        var missing = Library("GM98-Residual-0.999-b447561a", "residual", false, false);
        CaptureManager("library-manager", [current, previous, missing]);
        CaptureManager("library-manager-missing", [missing]);

        void CaptureManager(string name, object[] rows)
        {
            var report = JsonSerializer.SerializeToElement(new { libraries = rows });
            using var dialog = new LibraryManager(_ => Task.FromResult(report), UseSystemColors, previewLayoutScale, artworkIsCompact == true);
            CapturePolishDialog(dialog, name, capture => dialog.ReadyForCapture += capture);
        }
    }

    private void CaptureRequiredFilesFixture()
    {
        using var dialog = CreateRequiredFilesDialog(sourceReport);
        CapturePolishDialog(dialog, "required-files", capture => dialog.Shown += (_, _) => capture());
    }

    private async Task CaptureOriginalFileReferences()
    {
        var args = new List<string> { "inspect", sourceBeside, "--requirements-only" };
        AddMsiForEarlierPackage(args);
        var requirements = await Run(args);
        foreach (var (key, expected) in new[]
        {
            ("input", "3229b09b9d7d9f3f4793b0d9b34fe6abc75cfa4a2503c0c90f43ff651ba7f2c0"),
            ("sc55", "9c17f85e784dc1549ac1f98d457b353393331f6b"),
            ("mt32", "13f06b38f0d9e0fc050b6503ab777bb938603260"),
            ("canvas", "3bc9a68703bd09459283b6b45d01d08feaffb744"),
            ("virtual", "VSC.vxd"),
        })
        {
            using var dialog = CreateRequiredFilesDialog(requirements);
            dialog.CheckReferencePreview(key, expected, preview!);
            CapturePolishDialog(dialog, $"required-files-{key}", capture => dialog.Shown += (_, _) => capture());
        }
    }

    private void CapturePolishDialog(Form dialog, string name, Action<Action> register)
    {
        ApplyArchiveIcon(dialog);
        Exception? failure = null;
        dialog.Opacity = 0;
        register(() => dialog.BeginInvoke(() =>
        {
            try
            {
                dialog.PerformLayout();
                using var bitmap = new Bitmap(dialog.Width, dialog.Height);
                dialog.DrawToBitmap(bitmap, new Rectangle(Point.Empty, dialog.Size));
                bitmap.Save(Path.Combine(preview!, name + ".png"));
            }
            catch (Exception error) { failure = error; }
            finally { dialog.Close(); }
        }));
        dialog.ShowDialog(this);
        if (failure is not null) throw new InvalidOperationException($"Could not capture {name}.", failure);
    }

    private async Task CaptureReviewRecoveryFixture()
    {
        if (!NeedsRecovery) return;
        var detected = legacyInstall;
        if (AutomaticRecoveryPath is { } automatic)
        {
            Require(next.Enabled && AcceptButton == next && !locateRecovery.Visible,
                "A verified recovery copy must allow the update directly.");
            CapturePage("review-recovery-auto");
            Require(await ConfirmReviewedRecovery() == automatic, "Setup did not confirm the automatic recovery copy.");
            legacyInstall = JsonSerializer.SerializeToElement(new
            {
                version = StringProperty(detected, "version"),
                productCode = StringProperty(detected, "productCode")
            });
            ShowStep(Step.Review);
        }
        try
        {
            Require(!next.Enabled && locateRecovery.CanSelect, "Review must offer recovery when no verified copy was found.");
            await ValidateReviewedRecovery(Path.Combine(rehearsal!, "missing-original.msi"));
            Require(!next.Enabled && status.Text.Length != 0, "An invalid recovery installer enabled continuation.");
            CapturePage("review-recovery-blocked");
            if (!options.TryGetValue("--preview-recovery-msi", out var verified)) return;
            await ValidateReviewedRecovery(verified);
            Require(next.Enabled && ReviewCanStart && !locateRecovery.Visible, status.Text);
            CapturePage("review-recovery-ready");
        }
        finally
        {
            legacyInstall = detected;
            ShowStep(Step.Review);
        }
    }

    private async Task CaptureFinishFixtures()
    {
        ShowStep(Step.Review);
        SetStatus("Close QnD and any DAW using it, then choose Install to retry.");
        CapturePage("installing-blocked");
        var original = task;
        var active = Path.Combine(rehearsal!, "library", "ROMnézia – six sound banks");
        task = TaskKind.Install;
        ShowCompletion(active, activeKnown: true, reboot: false);
        Require(step == Step.Complete && HasBackupPage && next.Text == "Continue"
                && finishBackupHeading.Visible && finishBackup.Visible && finishRecall.Visible
                && preparedPath.ReadOnly && preparedPath.Text == active
                && copyLibraryPath.CanSelect && backupConfirmed.CanSelect && !backupConfirmed.Checked
                && !startStandalone.Visible,
            "Library completion must show backup advice and the copyable path before offering to open QnD.");
        string? copied = null;
        CopyLibraryPath(text => copied = text);
        Require(copied == active && status.Text == "Library path copied.", "Copy must use the whole library path and confirm it.");
        CapturePage("library-backup-copied");
        SetStatus("");
        CapturePage("library-backup");
        await Advance();
        Require(step == Step.Finish && next.Text == "Finish" && next.Enabled && back.Enabled
                && startStandalone.Visible && !startStandalone.Enabled && !startStandalone.Checked
                && !finishBackup.Visible && starRepository.CanSelect
                && Equals(starRepository.Tag, "https://github.com/TrueDeva/ROMnezia"),
            "The final page must allow Finish while holding Start Standalone until backup is confirmed.");
        CapturePage("finish-backup-pending");
        GoBack();
        Require(step == Step.Complete && preparedPath.Text == active && !backupConfirmed.Checked,
            "Back must return to the backup page and keep the library path.");
        backupConfirmed.Checked = true;
        await Advance();
        Require(step == Step.Finish && startStandalone.CanSelect && !startStandalone.Checked,
            "Backup confirmation must enable Start Standalone as an opt-in.");
        CapturePage("finish-install");
        startStandalone.Checked = true;
        GoBack();
        Require(backupConfirmed.Checked, "Returning to the backup page must retain confirmation.");
        backupConfirmed.Checked = false;
        await Advance();
        Require(!startStandalone.Checked && !startStandalone.Enabled, "Revoking backup confirmation must clear the start request.");
        task = TaskKind.Prepare;
        ShowCompletion(active, activeKnown: true, reboot: false);
        Require(step == Step.Complete && open.Visible && !startStandalone.Visible
                && finishBackupHeading.Visible && preparedPath.Text == active && !backupConfirmed.Checked,
            "Prepare only must show backup advice and offer to open the library.");
        CapturePage("library-backup-prepare");
        await Advance();
        Require(step == Step.Finish && next.Enabled && (!startStandalone.Visible || !startStandalone.Enabled),
            "Prepare only must reach Finish without offering an unchecked backup's launch.");
        CapturePage("finish-prepare");
        task = TaskKind.PluginOnly;
        ShowCompletion(active, activeKnown: true, reboot: false);
        Require(step == Step.Finish && !HasBackupPage && !back.Visible && preparedPath.Text == active
                && startStandalone.CanSelect && !startStandalone.Checked,
            "Programs only must go to Finish with an opt-in Start Standalone and the current library.");
        ShowCompletion(null, activeKnown: true, reboot: false);
        CapturePage("finish-programs-only");
        ShowCompletion(active, activeKnown: true, reboot: true);
        Require(step == Step.Finish && !startStandalone.Visible && !open.Visible && !finishBackupHeading.Visible,
            "Restart-required setup offered a launch action or backup advice before completion.");
        CapturePage("finish-restart");
        task = original;
    }
}
