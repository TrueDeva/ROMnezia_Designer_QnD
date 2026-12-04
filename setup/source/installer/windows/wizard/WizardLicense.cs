namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    private readonly LinkLabel welcomeLicenses = new()
    {
        Text = "Licenses",
        AutoSize = true,
        Anchor = AnchorStyles.Left,
        Margin = new Padding(12, 0, 8, 0)
    };
    private readonly Label licenseHeading = LabelFor("License and notices");
    private readonly Label licenseBadge = LabelFor("📄  GNU AGPL v3");
    private readonly string bundleRoot;

    private void BuildLicensePage()
    {
        var page = pages[(int)Step.License];
        page.Dock = DockStyle.None;
        page.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        page.Controls.Add(licenseHeading);
        licenseHeading.Margin = new Padding(4, 0, 4, 16);
        licenseBadge.AccessibleName = "GNU AGPL v3";
        licenseBadge.Padding = new Padding(10, 6, 10, 6);
        licenseBadge.Margin = new Padding(4, 0, 4, 14);
        page.Controls.Add(licenseBadge);
        page.Controls.Add(LabelFor("Use ROMnézia QnD to make music. You can study and modify its source."));
        page.Controls.Add(LabelFor("If you distribute QnD or a modified build,\nfollow the AGPL’s terms for sharing the corresponding source."));
        page.Controls.Add(LabelFor("The sound files you supply have their own terms."));
        var full = ButtonFor("Read full license");
        var notices = ButtonFor("Third-party notices");
        var links = Buttons(full, notices);
        links.Dock = DockStyle.None;
        links.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        links.Anchor = AnchorStyles.None;
        links.Margin = new Padding(0, 16, 0, 0);
        page.Controls.Add(links);
        foreach (var label in page.Controls.OfType<Label>())
        {
            label.Anchor = AnchorStyles.None;
            label.TextAlign = ContentAlignment.MiddleCenter;
        }
        full.Click += (_, _) => OpenLicenseViewer(showThirdParty: false);
        notices.Click += (_, _) => OpenLicenseViewer(showThirdParty: true);
        welcomeLicenses.LinkClicked += (_, _) => OpenLicenseViewer(showThirdParty: false);
    }

    private void FitLicensePage()
    {
        var page = pages[(int)Step.License];
        if (page.Parent is not { } host || host.ClientSize.Width == 0) return;
        var scale = previewLayoutScale > 0 ? previewLayoutScale : DeviceDpi / 96f;
        var width = Math.Min(host.ClientSize.Width, (int)Math.Round(520 * scale));
        page.SuspendLayout();
        page.MinimumSize = new Size(width, 0);
        page.MaximumSize = new Size(width, 0);
        foreach (var label in page.Controls.OfType<Label>())
            label.MaximumSize = new Size(Math.Max(1, width - label.Margin.Horizontal), 0);
        if (page.Controls.OfType<FlowLayoutPanel>().SingleOrDefault() is { } actions)
            actions.MaximumSize = new Size(width, 0);
        page.ResumeLayout(true);
        page.Location = new Point((host.ClientSize.Width - page.Width) / 2,
                                  Math.Max(0, (host.ClientSize.Height - page.Height) / 2));
    }

    private void ApplyLicenseAppearance()
    {
        var system = UseSystemColors;
        licenseHeading.Font = titleFont;
        licenseBadge.Font = emphasis;
        licenseBadge.BackColor = system ? SystemColors.Highlight : SelectedPaper;
        licenseBadge.ForeColor = system ? SystemColors.HighlightText : Ink;
        welcomeLicenses.BackColor = system ? SystemColors.Control : FooterPaper;
        welcomeLicenses.LinkColor = system ? SystemColors.HotTrack : Primary;
        welcomeLicenses.VisitedLinkColor = welcomeLicenses.LinkColor;
        welcomeLicenses.ActiveLinkColor = system ? SystemColors.HotTrack : Ink;
        welcomeLicenses.DisabledLinkColor = system ? SystemColors.GrayText : MutedInk;
    }

    private LicenseViewer CreateLicenseViewer(bool showThirdParty) =>
        new(bundleRoot, showThirdParty, UseSystemColors, artworkIsCompact == true, previewLayoutScale);

    private void OpenLicenseViewer(bool showThirdParty)
    {
        try
        {
            using var viewer = CreateLicenseViewer(showThirdParty);
            viewer.ShowDialog(this);
        }
        catch (IOException error) { SetStatus(error.Message); }
        catch (UnauthorizedAccessException error) { SetStatus(error.Message); }
    }

    private async Task RehearseLicense()
    {
        Require(welcomeLicenses.CanSelect, "Licenses must be keyboard-accessible from Welcome.");
        CaptureLicenseViewer("license-welcome-viewer", showThirdParty: false);
        Require(step == Step.Task, "Closing the viewer changed the selected task.");

        await StartTask(TaskKind.Install);
        Require(step == Step.License && next.Text == "Continue" && AcceptButton == next && back.CanSelect
                && !guide.Visible && !compactGuide.Visible, "Combined setup must show the unnumbered license step.");
        CapturePage("license");
        CaptureLicenseViewer("license-full-text", showThirdParty: false);
        CaptureLicenseViewer("license-third-party", showThirdParty: true);
        next.Focus();
        var enterHandled = ProcessDialogKey(Keys.Enter);
        Require(enterHandled && step == Step.Sources && (guide.Visible || compactGuide.Visible),
                $"Continue did not open the first numbered sound step (Enter handled: {enterHandled}, page: {step}).");
        GoBack();
        Require(step == Step.License, "Back from Original files must return to the license.");
        GoBack();
        Require(step == Step.Task, "Back from the license must return to Welcome.");

        await StartTask(TaskKind.PluginOnly);
        Require(step == Step.License && next.Enabled, "Install VST3 and Standalone must show the license.");
        await Advance();
        Require(step == Step.Review && !guide.Visible && !compactGuide.Visible, "Programs-only Continue must go to Review.");
        CapturePage("license-review");
        GoBack();
        Require(step == Step.License, "Programs-only Back must return to the license.");
        GoBack();
        Require(step == Step.Task, "Back from the license must return to Welcome.");

        if (installedFixture is not null)
        {
            await StartTask(TaskKind.Prepare);
            Require(step == Step.Sources, "Prepare sound library must go directly to Original files.");
            GoBack();
            Require(step == Step.Task, "Prepare sound library Back must return to Welcome.");
        }
    }

    private void CaptureLicenseViewer(string name, bool showThirdParty)
    {
        using var viewer = CreateLicenseViewer(showThirdParty);
        var expected = showThirdParty
            ? Path.Combine(bundleRoot, "notices", "NSIS-Notice.txt")
            : Path.Combine(bundleRoot, "support", "docs", "licenses", "LICENSE");
        Require(viewer.NoticeTitles.Contains("NSIS · zlib/libpng") && viewer.NoticeTitles.Contains("Python runtime"),
                "The offline component index is incomplete.");
        Require(viewer.DocumentTitle == (showThirdParty ? "NSIS · zlib/libpng" : "ROMnézia QnD"),
                "Setup opened the wrong license document.");
        Require(viewer.DocumentText == File.ReadAllText(expected), "The viewer must copy the original bundled text.");
        Exception? failure = null;
        viewer.Opacity = 0;
        viewer.Shown += (_, _) => viewer.BeginInvoke(() =>
        {
            try
            {
                void Capture(string filename)
                {
                    viewer.PerformLayout();
                    using var bitmap = new Bitmap(viewer.Width, viewer.Height);
                    viewer.DrawToBitmap(bitmap, new Rectangle(Point.Empty, viewer.Size));
                    bitmap.Save(Path.Combine(preview!, filename + ".png"));
                }

                Capture(name);
                if (showThirdParty)
                {
                    if (artworkIsCompact == true)
                    {
                        viewer.ToggleCompactIndex();
                        Require(viewer.CompactIndexVisible, "Compact setup must open the full-width notice index.");
                        Capture("license-component-index");
                    }
                    Require(viewer.OpenNotice("Tabula Sonora specification") && !viewer.CompactIndexVisible,
                            "Selecting the Tabula Sonora notice must open its reader.");
                    Require(viewer.DocumentText == File.ReadAllText(Path.Combine(bundleRoot,
                                "support/docs/licenses/TabulaSonora-spec-BSD-3-Clause.txt"))
                            && viewer.ReadingText.Contains("1.\t") && viewer.ReadingText.Contains("3.\t"),
                            "The Tabula Sonora notice must retain its original copy text and show the numbered clauses.");
                    Capture("license-tabula-sonora");
                    Require(viewer.OpenNotice("JUCE") && viewer.ReadingText.Contains("The JUCE Licence")
                            && !viewer.ReadingText.Contains("[AGPLv3]", StringComparison.Ordinal)
                            && viewer.ReadingText.Contains("•\tAudioUnitSDK"),
                            "The JUCE reader must lay out its headings, references and dependency list.");
                    Capture("license-juce");
                }
            }
            catch (Exception error) { failure = error; }
            finally { viewer.Close(); }
        });
        viewer.ShowDialog(this);
        if (failure is not null) throw new InvalidOperationException("Could not capture the license viewer.", failure);
    }
}
