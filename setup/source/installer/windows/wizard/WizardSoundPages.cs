using System.Buffers.Binary;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.Media;
using System.Text.Json;

namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    private const int PcmWaveHeaderBytes = 44;

    private readonly Button chooseSource = ButtonFor("Choose folder…");
    private readonly Button checkBeside = ButtonFor("Scan beside Setup");
    private readonly Button rescan = ButtonFor("Scan again");
    private readonly Button files = ButtonFor("View required files");
    private readonly TextBox sourcePath = PathDisplay("Original sound files folder");
    private readonly Label sourceHint = LabelFor("View the file list first. Then scan beside Setup or choose the folder where you keep your originals.");
    private readonly Label sourceMessage = LabelFor("");
    private readonly TableLayoutPanel sourceRoster = Page(2);
    private readonly Label[] bankNames = Banks.Select(bank => LabelFor(bank.Name)).ToArray();
    private readonly Label[] bankStatus = Banks.Select(_ => LabelFor("Not checked")).ToArray();

    private static readonly (string Label, string Explanation)[] WarholTechniqueHelp =
    [
        ("Leave out fine detail", "The fit skips the fastest changes in the original sound. Higher strengths leave out more fine detail."),
        ("Skip patches of detail", "The starting noise seed picks patches of detail for the fit to skip. Higher strengths skip more patches."),
        ("Stop fitting early", "The fit stops partway toward your chosen target. Higher strengths stop sooner, leaving more of the starting noise in the result."),
    ];
    private readonly RadioButton standard = RadioFor("Approximation (The Boring Experience)");
    private readonly RadioButton audioWarhol = RadioFor("Audio-Warhol");
    private readonly Button soundMethodInfo = SoundInfoButton("About sound synthesis and reporting bugs");
    private readonly Button methodAdvanced = ButtonFor("Advanced options…");
    private readonly Button[] warholHelp = WarholTechniqueHelp.Select(item => SoundInfoButton($"Help for {item.Label}")).ToArray();
    private readonly CheckBox warholDetail = CheckFor(WarholTechniqueHelp[0].Label);
    private readonly CheckBox warholInk = CheckFor(WarholTechniqueHelp[1].Label);
    private readonly CheckBox warholShortFit = CheckFor(WarholTechniqueHelp[2].Label);
    private readonly ComboBox warholStrength = new()
    {
        DropDownStyle = ComboBoxStyle.DropDownList, Width = 150, AccessibleName = "Strength to generate"
    };
    private readonly RadioButton approximate = RadioFor("Fitted sound");
    private readonly RadioButton residual = RadioFor("Difference from the original (Residual)");
    private readonly ComboBox fit = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 150, AccessibleName = "Fit" };
    private readonly Button generateNoise = ButtonFor("Hold to create noise");
    private readonly Button auditionNoise = ButtonFor("Hear your generated noise");
    private static readonly (string Id, string Label)[] AuditionTones =
    [
        ("gm-piano", "Grand Piano"),
        ("sc55-piano", "Classic Piano"),
        ("sc55-picked-bass", "Picked Bass"),
        ("sc55-snare", "Snare"),
        ("gm-crystal", "Crystal"),
        ("gm-seashore", "Seashore"),
        ("gm-helicopter", "Helicopter")
    ];
    private readonly ComboBox auditionTone = new()
    {
        DropDownStyle = ComboBoxStyle.DropDownList, Width = 190, AccessibleName = "Preview sound"
    };
    private readonly Button retryAudition = ButtonFor("Retry preview");
    private readonly TableLayoutPanel synthesisAuditions = Page();
    private readonly Label noiseStatus = LabelFor("");
    private readonly HoldMeter noiseProgress = new();
    private readonly System.Windows.Forms.Timer noiseTimer = new() { Interval = 20 };
    private readonly System.Windows.Forms.Timer synthesisTimer = new();
    private readonly Button stopAudition = ButtonFor("Stop");
    private readonly Label auditionStatus = LabelFor("");
    private readonly Dictionary<string, Button> auditionButtons = new(StringComparer.Ordinal);
    private string? playingAudition, lastAudition;
    private readonly Stopwatch noiseHold = new();
    private HoldInput heldBy;
    private uint? seed;
    private MemoryStream? noiseWave;
    private SoundPlayer? noisePlayer;
    private readonly Dictionary<int, Dictionary<string, byte[]>> auditionCache = [];
    private int auditionRevision;
    private bool preparingAudition;
    private string? auditionError;
    private Dictionary<string, byte[]>? synthesisClips =>
        auditionCache.GetValueOrDefault(auditionTone.SelectedIndex);
    private MemoryStream? synthesisWave;
    private SoundPlayer? synthesisPlayer;

    private int WarholTechniques => (warholDetail.Checked ? 1 : 0) | (warholInk.Checked ? 2 : 0)
        | (warholShortFit.Checked ? 4 : 0);
    private string LibraryOutput => audioWarhol.Checked && residual.Checked ? "residual" : "approximation";
    private string WarholStrength => WarholStrengths[warholStrength.SelectedIndex].ToLowerInvariant();

    private void BuildSoundPages()
    {
        var sources = pages[(int)Step.Sources];
        chooseSource.AccessibleName = "Choose original files folder";
        chooseSource.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        sources.Controls.Add(LabelFor("No ROMs are bundled. Supply your own ROMs. Setup keeps only the SC-55 control and CPU ROMs "
            + "and the MT-32 control ROM in your prepared library for playback."), 0, 0);
        sources.Controls.Add(sourceHint, 0, 1);
        sources.Controls.Add(Buttons(files), 0, 2);
        sources.Controls.Add(Buttons(checkBeside, chooseSource, rescan), 0, 3);
        sources.Controls.Add(sourcePath, 0, 4);
        sources.Controls.Add(sourceMessage, 0, 5);
        sourceRoster.Visible = false;
        sourceRoster.Margin = new Padding(0, 5, 0, 7);
        sourceRoster.ColumnStyles[0].Width = 38;
        sourceRoster.ColumnStyles[1].Width = 62;
        for (var i = 0; i < Banks.Length; ++i)
        {
            var name = bankNames[i];
            var result = bankStatus[i];
            result.AccessibleName = Banks[i].Name + " verification";
            sourceRoster.Controls.Add(name, 0, i);
            sourceRoster.Controls.Add(result, 1, i);
            void FitBank()
            {
                var width = sourceRoster.ClientSize.Width;
                name.MaximumSize = new Size(Math.Max(1, (int)(width * .38) - name.Margin.Horizontal), 0);
                result.MaximumSize = new Size(Math.Max(1, (int)(width * .62) - result.Margin.Horizontal), 0);
            }
            sourceRoster.ClientSizeChanged += (_, _) => FitBank();
        }
        sources.Controls.Add(sourceRoster, 0, 6);

        BuildMethodPages();

        var noise = pages[(int)Step.Noise];
        noise.Controls.Add(LabelFor("Press and hold the button for 1 second. With the button focused, you can also hold Space."));
        noise.Controls.Add(Buttons(generateNoise));
        noise.Controls.Add(noiseProgress);
        noise.Controls.Add(noiseStatus);
        noise.Controls.Add(Buttons(auditionNoise));
        auditionTone.Items.AddRange(AuditionTones.Select(tone => tone.Label).ToArray());
        auditionTone.SelectedIndex = 0;
        var toneLabel = LabelFor("Preview sound");
        toneLabel.Anchor = AnchorStyles.Left;
        var previewSound = Buttons(toneLabel, auditionTone);
        previewSound.Margin = new Padding(0, 12, 0, 4);
        synthesisAuditions.Controls.Add(previewSound);
        auditionTone.SelectedIndexChanged += async (_, _) =>
        {
            auditionError = null;
            lastAudition = null;
            StopSynthesis();
            UpdateActions();
            await PrepareSynthesisAuditions();
        };
        retryAudition.Click += async (_, _) => await PrepareSynthesisAuditions();
        var listen = Buttons();
        foreach (var name in AuditionNames)
        {
            var button = ButtonFor(name);
            if (name != "Standard")
                button.AccessibleDescription = $"Play {name} and select it for the library.";
            button.Click += (_, _) => PlaySynthesis(name);
            auditionButtons.Add(name, button);
            listen.Controls.Add(button);
        }
        stopAudition.AccessibleName = "Stop synthesis audition";
        stopAudition.Click += (_, _) => StopSynthesis();
        listen.Controls.Add(stopAudition);
        synthesisAuditions.Controls.Add(listen);
        synthesisAuditions.Controls.Add(auditionStatus);
        synthesisAuditions.Controls.Add(Buttons(retryAudition));
        var strengthLabel = LabelFor("Strength to generate");
        strengthLabel.Anchor = AnchorStyles.Left;
        warholStrength.Anchor = AnchorStyles.Left;
        var strengthRow = Buttons(strengthLabel, warholStrength);
        strengthRow.Margin = new Padding(0, 8, 0, 0);
        synthesisAuditions.Controls.Add(strengthRow);
        noise.Controls.Add(synthesisAuditions);
        synthesisTimer.Tick += (_, _) => StopSynthesis();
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
        standard.Click += (_, _) => SelectSynthesis(useWarhol: false);
        audioWarhol.Click += (_, _) => SelectSynthesis(useWarhol: true);
        foreach (var technique in new[] { warholDetail, warholInk, warholShortFit })
            technique.CheckedChanged += (_, _) =>
            {
                if (step == Step.Warhol && WarholTechniques == 0)
                {
                    technique.Checked = true;
                    return;
                }
                SynthesisInputChanged();
            };
        fit.SelectedIndexChanged += (_, _) => SynthesisInputChanged();
        warholStrength.SelectedIndexChanged += (_, _) => UpdateActions();
        approximate.Click += (_, _) => SelectMethod(useResidual: false);
        residual.Click += (_, _) => SelectMethod(useResidual: true);
        chooseSource.Click += async (_, _) =>
        {
            if (PickFolder(sourcePath)) await Inspect();
        };
        checkBeside.Click += async (_, _) => { sourcePath.Text = sourceBeside; await Inspect(); };
        rescan.Click += async (_, _) => await Inspect();
        files.Click += async (_, _) => await ShowRequiredFiles();
    }

    private void BuildMethodPages()
    {
        standard.Checked = true;
        approximate.Checked = true;
        warholDetail.Checked = warholInk.Checked = warholShortFit.Checked = true;
        warholStrength.Items.AddRange(WarholStrengths);
        warholStrength.SelectedIndex = 1;
        fit.Items.AddRange(["0.9", "0.99", "0.999", "0.999999999"]);
        fit.SelectedItem = "0.999";

        var method = pages[(int)Step.Method];
        var standardDescription = LabelFor("Stay close to your original sounds.");
        var warholDescription = LabelFor("Leave parts of the sound unfinished and hear what happens.");
        standardDescription.Margin = warholDescription.Margin = new Padding(22, 0, 4, 8);
        method.Controls.Add(standard, 0, 0);
        method.Controls.Add(standardDescription, 0, 1);
        method.Controls.Add(audioWarhol, 0, 2);
        method.Controls.Add(warholDescription, 0, 3);

        soundMethodInfo.Click += (_, _) => ShowSoundInfo(soundMethodInfo, CreateSoundMethodInfo());
        var help = Buttons(soundMethodInfo, LabelFor("A new noise seed can change the library."));
        help.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        help.Margin = new Padding(0, 12, 0, 7);
        help.Controls[1].Anchor = AnchorStyles.Left;
        method.Controls.Add(help, 0, 4);
        method.Controls.Add(Buttons(methodAdvanced), 0, 5);
        var fitRow = Buttons(LabelFor("Fit"), fit, LabelFor("More nines, closer fit."));
        fitRow.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        fitRow.Margin = new Padding(7, 4, 0, 0);
        fitRow.Visible = false;
        method.Controls.Add(fitRow, 0, 6);
        var fitExpanded = false;
        methodAdvanced.Click += (_, _) =>
        {
            fitExpanded = !fitExpanded;
            fitRow.Visible = fitExpanded;
            methodAdvanced.Text = fitExpanded ? "Hide advanced options" : "Advanced options…";
        };

        var warhol = pages[(int)Step.Warhol];
        warhol.Controls.Add(LabelFor("Choose what to leave out. Keep at least one technique selected."), 0, 0);
        var techniques = Page(2);
        techniques.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        techniques.ColumnStyles[0] = new ColumnStyle(SizeType.AutoSize);
        techniques.ColumnStyles[1] = new ColumnStyle(SizeType.AutoSize);
        var choices = new[] { warholDetail, warholInk, warholShortFit };
        for (var i = 0; i < choices.Length; i++)
        {
            var index = i;
            var info = warholHelp[index];
            choices[index].Anchor = AnchorStyles.Left;
            info.Anchor = AnchorStyles.Left;
            techniques.Controls.Add(choices[index], 0, index);
            techniques.Controls.Add(info, 1, index);
            info.Click += (_, _) => ShowSoundInfo(info, CreateWarholTechniqueInfo(index));
        }
        warhol.Controls.Add(techniques, 0, 1);
        warhol.Controls.Add(LabelFor("What to keep"), 0, 2);
        approximate.Margin = residual.Margin = new Padding(4, 4, 4, 4);
        approximate.AccessibleDescription = "Use the fitted sound to prepare the library.";
        residual.AccessibleDescription = "Keep the difference left after subtracting the fitted sound from the original.";
        warhol.Controls.Add(approximate, 0, 3);
        warhol.Controls.Add(residual, 0, 4);
        warhol.Controls.Add(LabelFor("You’ll choose the strength on the preview page."), 0, 5);
    }

    private static Button SoundInfoButton(string name) => new()
    {
        Text = "ℹ️", AccessibleName = name, Size = new Size(36, 30)
    };

    private void ShowSoundInfo(Button trigger, Form dialog)
    {
        using (dialog) dialog.ShowDialog(this);
        trigger.Focus();
    }

    private Form CreateSoundMethodInfo() =>
        new SoundInfoDialog("Sound method", "How your library is made", new Size(590, 306), UseSystemColors, previewLayoutScale,
            "Setup starts with high-resolution white noise at 4× the sample rate, fits it to your original sounds, "
                + "then downsamples the result for playback.",
            "Audio-Warhol leaves parts of that fit unfinished. Its technique choices let you decide what to leave out.",
            "A new random noise seed can change how a fresh library sounds, even with the same settings. "
                + "Once prepared, the library plays the same saved samples each time.",
            "If you hear a bug, keep that library. Send a QnD debug report with the patch and notes you played, "
                + "plus library-receipt.json from your library folder. It records the seed and recipe.");

    private Form CreateWarholTechniqueInfo(int index)
    {
        var (label, explanation) = WarholTechniqueHelp[index];
        return new SoundInfoDialog("Audio-Warhol", label, new Size(510, 172), UseSystemColors, previewLayoutScale, explanation);
    }

    private sealed class SoundInfoDialog : SetupUtilityDialog
    {
        internal SoundInfoDialog(string caption, string heading, Size clientSize, bool highContrast, float previewScale,
                                 params string[] paragraphs)
            : base($"ROMnézia QnD · {caption}", clientSize, highContrast, previewScale)
        {
            var layout = new TableLayoutPanel
            {
                Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Padding = new Padding(20, 16, 20, 12)
            };
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.Controls.Add(Heading(heading), 0, 0);

            var readingArea = new Panel { Dock = DockStyle.Fill, AutoScroll = true, Margin = Padding.Empty };
            var copy = Page();
            foreach (var paragraph in paragraphs) copy.Controls.Add(LabelFor(paragraph));
            readingArea.Controls.Add(copy);
            readingArea.ClientSizeChanged += (_, _) => FitPage(copy, readingArea.ClientSize.Width);
            layout.Controls.Add(readingArea, 0, 1);

            var close = DialogAction("Close");
            close.DialogResult = DialogResult.Cancel;
            var footer = Buttons(close);
            footer.FlowDirection = FlowDirection.RightToLeft;
            layout.Controls.Add(footer, 0, 2);
            Controls.Add(layout);
            AcceptButton = CancelButton = close;
        }
    }

    private void UpdateSoundActions()
    {
        sourcePath.Visible = sourcePath.TextLength != 0;
        sourceHint.Visible = sourcePath.TextLength == 0;
        sourceMessage.Visible = sourcePath.TextLength != 0;
        rescan.Visible = sourcePath.TextLength != 0;
        rescan.Enabled = !busy;
        var scale = previewLayoutScale > 0 ? previewLayoutScale : DeviceDpi / 96f;
        var actionHeight = (int)Math.Round(36 * scale);
        var infoSize = new Size((int)Math.Round(36 * scale), (int)Math.Round(30 * scale));
        soundMethodInfo.Size = infoSize;
        foreach (var info in warholHelp) info.Size = infoSize;
        foreach (var action in new[] { chooseSource, checkBeside, rescan, files,
                                      generateNoise, auditionNoise })
            action.MinimumSize = new Size(action.MinimumSize.Width, actionHeight);
        chooseSource.Text = sourcePath.TextLength == 0 ? "Choose folder…" : "Change folder…";
        fit.Enabled = !busy;
        auditionNoise.Enabled = seed.HasValue && !busy;
        synthesisAuditions.Visible = seed.HasValue;
        synthesisAuditions.Enabled = !busy;
        UpdateAuditionState();
    }

    private void DisposeSoundPages()
    {
        noiseTimer.Dispose();
        ReleaseNoise();
        synthesisTimer.Dispose();
    }

    private sealed class HoldMeter : Control
    {
        private int value;

        [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
        public int Value
        {
            get => value;
            set
            {
                if (this.value == value) return;
                this.value = value;
                Invalidate();
                AccessibilityNotifyClients(AccessibleEvents.ValueChange, -1);
            }
        }

        public HoldMeter()
        {
            Dock = DockStyle.Top;
            Height = 8;
            TabStop = false;
            Visible = false;
            AccessibleName = "Noise hold progress";
            AccessibleRole = AccessibleRole.ProgressBar;
            SetStyle(ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        }

        protected override AccessibleObject CreateAccessibilityInstance() => new MeterAccessibleObject(this);

        protected override void OnPaint(PaintEventArgs e)
        {
            var useSystem = FindForm() is Wizard wizard && wizard.UseSystemColors;
            e.Graphics.Clear(useSystem ? SystemColors.Control : FooterPaper);
            using var fill = new SolidBrush(useSystem ? SystemColors.Highlight : Color.FromArgb(169, 86, 36));
            e.Graphics.FillRectangle(fill, 0, 0, Width * Value / NoiseHoldMilliseconds, Height);
        }

        private sealed class MeterAccessibleObject(HoldMeter meter) : ControlAccessibleObject(meter)
        {
            public override string? Value
            {
                get => $"{meter.Value * 100 / NoiseHoldMilliseconds}%";
                set { }
            }
        }
    }

    private void SelectMethod(bool useResidual)
    {
        if (!audioWarhol.Checked) return;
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
        ClearSynthesisAuditions();
        UpdateActions();
    }

    private void ClearSynthesisAuditions()
    {
        ++auditionRevision;
        auditionCache.Clear();
        auditionError = null;
        lastAudition = null;
        StopSynthesis();
    }

    private void StopSynthesis()
    {
        synthesisTimer.Stop();
        playingAudition = null;
        synthesisPlayer?.Stop();
        synthesisPlayer?.Dispose();
        synthesisPlayer = null;
        synthesisWave?.Dispose();
        synthesisWave = null;
        UpdateAuditionState();
    }

    private async Task PrepareSynthesisAuditions()
    {
        var index = auditionTone.SelectedIndex;
        if (IsDisposed || Disposing || busy || preparingAudition || step != Step.Noise
            || index < 0 || synthesisClips is not null || seed is not uint selectedSeed)
            return;

        var revision = auditionRevision;
        var standardOnly = !audioWarhol.Checked;
        var names = standardOnly ? AuditionNames.Take(1) : AuditionNames;
        var arguments = new List<string> { "audition-synthesis", "--source-folder", sourcePath.Text,
            "--mode", LibraryOutput, "--fit", fit.Text, "--seed", selectedSeed.ToString(CultureInfo.InvariantCulture),
            "--audio-warhol-techniques", WarholTechniques.ToString(CultureInfo.InvariantCulture),
            "--audition-tone", AuditionTones[index].Id };
        if (standardOnly) arguments.Add("--audition-standard-only");
        preparingAudition = true;
        auditionError = null;
        UpdateAuditionState();
        try
        {
            var result = await RunLibrary([.. arguments]);
            if (IsDisposed || Disposing || revision != auditionRevision) return;
            if (result.GetProperty("seed").GetUInt32() != selectedSeed)
                throw new InvalidOperationException("The preview returned a different noise seed. Try again.");
            var audio = result.GetProperty("audio");
            var clips = new Dictionary<string, byte[]>();
            foreach (var name in names)
            {
                var clip = audio.GetProperty(name.ToLowerInvariant()).GetBytesFromBase64();
                if (clip.Length <= PcmWaveHeaderBytes || !clip.AsSpan(0, 4).SequenceEqual("RIFF"u8)
                    || !clip.AsSpan(8, 4).SequenceEqual("WAVE"u8))
                    throw new InvalidOperationException("Setup could not read the preview audio.");
                clips.Add(name, clip);
            }
            auditionCache[index] = clips;
        }
        catch (Exception error)
        {
            if (!IsDisposed && !Disposing && revision == auditionRevision && index == auditionTone.SelectedIndex)
                auditionError = error.Message;
        }
        finally
        {
            preparingAudition = false;
            if (!IsDisposed && !Disposing)
            {
                UpdateActions();
                if (revision != auditionRevision || index != auditionTone.SelectedIndex)
                    _ = PrepareSynthesisAuditions();
            }
        }
    }

    private void PlaySynthesis(string name)
    {
        if (synthesisClips is null || !synthesisClips.TryGetValue(name, out var clip)) return;
        SetStatus("");
        try
        {
            noisePlayer?.Stop();
            StopSynthesis();
            var bytesPerSecond = BinaryPrimitives.ReadUInt32LittleEndian(clip.AsSpan(28, 4));
            if (bytesPerSecond == 0) throw new InvalidDataException("Setup could not read the audition duration.");
            synthesisWave = new MemoryStream(clip, writable: false);
            synthesisPlayer = new SoundPlayer(synthesisWave);
            if (preview is null) synthesisPlayer.Play();
            playingAudition = lastAudition = name;
            synthesisTimer.Interval = (int)Math.Clamp(Math.Ceiling((clip.Length - (double)PcmWaveHeaderBytes) * 1000 / bytesPerSecond),
                1, int.MaxValue);
            synthesisTimer.Start();
            var strength = Array.IndexOf(WarholStrengths, name);
            if (strength >= 0) warholStrength.SelectedIndex = strength;
            UpdateAuditionState();
        }
        catch (Exception error)
        {
            StopSynthesis();
            SetStatus(error.Message);
        }
    }

    private void UpdateAuditionState()
    {
        var clips = synthesisClips;
        var compare = audioWarhol.Checked;
        var current = auditionTone.SelectedIndex;
        auditionStatus.Text = auditionError ?? (preparingAudition && clips is null && current >= 0
            ? $"Preparing {AuditionTones[current].Label}…"
            : playingAudition is not null ? $"Playing  ·  {playingAudition}"
            : lastAudition is not null ? $"Last audition  ·  {lastAudition}" : "");
        if (retryAudition.Parent is Control retryRow) retryRow.Visible = auditionError is not null;
        retryAudition.Enabled = !busy && !preparingAudition;
        auditionStatus.Visible = auditionStatus.Text.Length != 0;
        if (warholStrength.Parent is Control strengthRow) strengthRow.Visible = compare;
        stopAudition.Enabled = !busy && playingAudition is not null;
        foreach (var (name, button) in auditionButtons)
        {
            button.Visible = compare || name == "Standard";
            button.Text = compare || name != "Standard" ? name : "Play preview";
            button.AccessibleName = compare && name == "Standard" ? "Audition Standard reference" : button.Text;
            button.Enabled = !busy && clips?.ContainsKey(name) == true;
            StyleButton(button, primary: name == playingAudition);
        }
    }

    private void BeginNoiseHold(HoldInput input)
    {
        if (step != Step.Noise || busy || heldBy != HoldInput.None) return;
        heldBy = input;
        SetStatus("");
        noisePlayer?.Stop();
        StopSynthesis();
        noiseStatus.Text = "Keep holding…";
        noiseProgress.Visible = true;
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
        noiseProgress.Value = 0;
        noiseProgress.Visible = false;
        noiseStatus.Text = seed.HasValue ? "✓  Noise ready. Choose Hear your generated noise to listen."
            : "Create noise to enable listening.";
        generateNoise.Text = seed.HasValue ? "Hold 1 second for new noise" : "Hold 1 second to create noise";
    }

    private void ReleaseNoise()
    {
        ClearSynthesisAuditions();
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
        noiseProgress.Visible = false;
        busy = true;
        noiseStatus.Text = "Creating noise…";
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
        await PrepareSynthesisAuditions();
    }

    private async Task Inspect()
    {
        ClearSynthesisAuditions();
        completeSources = false;
        sourceReport = default;
        sourceRoster.Visible = false;
        sourceMessage.Text = "Checking the selected folder…";
        SetStatus("");
        busy = true;
        UpdateActions();
        try
        {
            var arguments = new List<string> { "inspect", sourcePath.Text, "--no-note" };
            AddMsiForEarlierPackage(arguments);
            ShowSourceResults(await Run(arguments));
        }
        catch (Exception error)
        {
            sourceMessage.Text = "Setup could not check this folder. Choose another folder or scan again.";
            SetStatus(error.Message);
        }
        finally
        {
            busy = false;
            UpdateActions();
        }
        (completeSources ? next : files).Focus();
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
        sourcePath.Select(0, 0);
        var verified = 0;
        for (var i = 0; i < Banks.Length; ++i)
        {
            var key = Banks[i].Key;
            var bank = report.GetProperty(key);
            var inputs = BankInputs(report, key).ToArray();
            var ready = key == "input" ? StringProperty(bank, "status") == "Found" : StringProperty(bank, "status") == "found";
            if (ready) ++verified;
            var problems = inputs.Where(input => StringProperty(input, "status") != "Found")
                .Select(input => (StringProperty(input, "status") == "Wrong version" ? "Wrong version" : "Missing")
                    + "  ·  " + StringProperty(input, "filename"));
            bankStatus[i].Text = ready ? "Verified" : inputs.Length == 0
                ? "Setup files missing" : string.Join(Environment.NewLine, problems);
            bankStatus[i].AccessibleDescription = bankStatus[i].Text;
            bankNames[i].Visible = bankStatus[i].Visible = !ready;
        }
        StyleBankResults();
        completeSources = verified == Banks.Length;
        sourceRoster.Visible = !completeSources;
        sourceMessage.Text = $"{verified} of {Banks.Length} verified"
            + (completeSources ? "." : ". Add or replace the listed files, then scan again.");
    }

}
