using System.Drawing.Drawing2D;
using System.Drawing.Imaging;

namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    private static readonly Size RoomySize = new(900, 590);
    private static readonly Size CompactSize = new(600, 496);
    private static readonly Color Paper = Color.FromArgb(250, 246, 238);
    private static readonly Color Ink = Color.FromArgb(38, 33, 30);
    private static readonly Color MutedInk = Color.FromArgb(94, 83, 74);
    private static readonly Color Edge = Color.FromArgb(179, 158, 138);
    private static readonly Color Primary = Color.FromArgb(111, 52, 27);
    private static readonly Color SelectedPaper = Color.FromArgb(239, 221, 198);
    private static readonly Color FooterPaper = Color.FromArgb(238, 230, 217);
    private static readonly Color FieldPaper = Color.FromArgb(255, 253, 247);
    private static readonly int[] StandardGuideWidths = [20, 20, 20, 20, 20, 0];
    private static readonly int[] WarholGuideWidths = [17, 15, 19, 18, 18, 13];

    private readonly TableLayoutPanel shell = Page(2);
    private readonly TableLayoutPanel formSurface = Page();
    private readonly Label compactGuide = LabelFor("");
    private readonly CaseArtwork artwork = new();
    private readonly ProgressBar setupActivity = new()
    {
        Dock = DockStyle.Top,
        Height = 8,
        Margin = new Padding(4, 10, 4, 12),
        Style = ProgressBarStyle.Marquee,
        MarqueeAnimationSpeed = 0,
        AccessibleName = "Setup activity"
    };
    private FlowLayoutPanel? footer;
    private TableLayoutPanel? footerBar;
    private bool? artworkIsCompact;
    private bool? artworkIsPlain;
    private float previewLayoutScale;

    private bool UseSystemColors => SystemInformation.HighContrast || options.ContainsKey("--preview-contrast");

    private void BuildInstrumentCase()
    {
        Text = $"ROMnézia QnD {targetVersion} Setup";
        ApplyArchiveIcon(this);
        Font = SystemFonts.MessageBoxFont;
        AutoScaleMode = AutoScaleMode.Dpi;
        AutoScaleDimensions = new SizeF(96, 96);
        ClientSize = RoomySize;
        FormBorderStyle = FormBorderStyle.Sizable;
        StartPosition = FormStartPosition.CenterScreen;
        MinimizeBox = MaximizeBox = false;
        if (preview is not null) { ShowInTaskbar = false; Opacity = 0; }

        shell.Dock = formSurface.Dock = DockStyle.Fill;
        shell.AutoSize = formSurface.AutoSize = false;
        shell.ColumnStyles[0] = new ColumnStyle(SizeType.Absolute, 204);
        shell.ColumnStyles[1] = new ColumnStyle(SizeType.Percent, 100);
        shell.RowStyles.Add(new RowStyle(SizeType.Absolute, 0));
        shell.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        formSurface.Padding = new Padding(22, 18, 22, 0);
        foreach (var style in new[] { SizeType.AutoSize, SizeType.AutoSize, SizeType.AutoSize, SizeType.Percent,
                                      SizeType.AutoSize, SizeType.AutoSize, SizeType.AutoSize })
            formSurface.RowStyles.Add(new RowStyle(style, style == SizeType.Percent ? 100 : 0));

        guide.Margin = new Padding(0, 0, 0, 12);
        guide.GrowStyle = TableLayoutPanelGrowStyle.FixedSize;
        guide.RowCount = 1;
        for (var i = 0; i < stepLabels.Length; ++i)
        {
            stepLabels[i].Margin = new Padding(0, 0, 4, 0);
            stepLabels[i].Padding = new Padding(6, 7, 6, 7);
            stepLabels[i].Dock = DockStyle.Fill;
            stepLabels[i].TextAlign = ContentAlignment.MiddleLeft;
            guide.Controls.Add(stepLabels[i], i, 0);
        }
        compactGuide.Margin = new Padding(0, 0, 0, 10);
        compactGuide.Padding = new Padding(8, 4, 8, 4);
        compactGuide.Dock = DockStyle.Top;
        formSurface.Controls.Add(guide, 0, 0);
        formSurface.Controls.Add(compactGuide, 0, 1);

        heading.Font = titleFont;
        heading.Margin = new Padding(4, 2, 4, 14);
        formSurface.Controls.Add(heading, 0, 2);
        formSurface.Controls.Add(content, 0, 3);
        status.Padding = new Padding(8, 4, 8, 4);
        formSurface.Controls.Add(reviewActionBar, 0, 4);
        formSurface.Controls.Add(status, 0, 5);

        footer = Buttons(cancel, next, back);
        footer.FlowDirection = FlowDirection.RightToLeft;
        footer.WrapContents = false;
        footer.Padding = new Padding(8, 8, 8, 8);
        footer.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        footerBar = Page(2);
        footerBar.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        footerBar.RowCount = 1;
        footerBar.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        footerBar.Margin = new Padding(0, 7, 0, 0);
        footerBar.ColumnStyles[0] = new ColumnStyle(SizeType.AutoSize);
        footerBar.ColumnStyles[1] = new ColumnStyle(SizeType.Percent, 100);
        footerBar.Controls.Add(welcomeLicenses, 0, 0);
        footerBar.Controls.Add(footer, 1, 0);
        formSurface.Controls.Add(footerBar, 0, 6);
        foreach (var page in pages)
        {
            var host = new Panel { Dock = DockStyle.Fill, AutoScroll = true };
            host.Controls.Add(page);
            content.Controls.Add(host);
            host.ClientSizeChanged += (_, _) =>
            {
                if (page == pages[(int)Step.License]) FitLicensePage();
                else FitPage(page, host.ClientSize.Width);
            };
        }
        content.ClientSizeChanged += (_, _) =>
        {
            var width = Math.Max(1, content.ClientSize.Width - 12);
            heading.MaximumSize = status.MaximumSize = new Size(width, 0);
            UpdateProgressGuide();
        };
        shell.Controls.Add(artwork, 0, 1);
        shell.Controls.Add(formSurface, 1, 1);
        Controls.Add(shell);
        shell.SizeChanged += (_, _) => FitInstrumentCase();
        DpiChanged += (_, _) =>
        {
            if (preview is null) BeginInvoke(FitIntoScreen);
        };
    }

    private void FitInitialWindow()
    {
        var bounds = Screen.FromControl(this).WorkingArea;
        ClientSize = LogicalToDeviceUnits(RoomySize);
        Size = new Size(Math.Min(Width, bounds.Width), Math.Min(Height, bounds.Height));
        Location = new Point(bounds.Left + (bounds.Width - Width) / 2,
                             bounds.Top + (bounds.Height - Height) / 2);
        FitInstrumentCase();
    }

    private void FitIntoScreen()
    {
        var bounds = Screen.FromControl(this).WorkingArea;
        Size = new Size(Math.Min(Width, bounds.Width), Math.Min(Height, bounds.Height));
        Location = new Point(
            Math.Clamp(Left, bounds.Left, Math.Max(bounds.Left, bounds.Right - Width)),
            Math.Clamp(Top, bounds.Top, Math.Max(bounds.Top, bounds.Bottom - Height)));
        FitInstrumentCase();
    }

    private void FitInstrumentCase()
    {
        var scale = previewLayoutScale > 0 ? previewLayoutScale : DeviceDpi / 96f;
        var width = shell.ClientSize.Width / scale;
        var height = shell.ClientSize.Height / scale;
        var plain = UseSystemColors || height < 460;
        var compact = plain || width < 820 || height < 555;
        if (artworkIsCompact != compact || artworkIsPlain != plain)
        {
            artworkIsCompact = compact;
            artworkIsPlain = plain;
            shell.SuspendLayout();
            artwork.SetLayout(compact, plain);
            shell.SetCellPosition(artwork, new TableLayoutPanelCellPosition(compact ? 1 : 0, compact ? 0 : 1));
            shell.ResumeLayout(false);
        }
        artwork.BackColor = UseSystemColors ? SystemColors.Window : Paper;
        artwork.ForeColor = UseSystemColors ? SystemColors.WindowText : Ink;
        var rail = compact ? 0 : (int)Math.Round(218 * scale);
        var banner = compact ? (int)Math.Round((plain ? 32 : 64) * scale) : 0;
        if (shell.ColumnStyles[0].Width != rail) shell.ColumnStyles[0].Width = rail;
        if (shell.RowStyles[0].Height != banner) shell.RowStyles[0].Height = banner;
        if (footer is not null)
        {
            var size = new Size((int)Math.Round(76 * scale), (int)Math.Round(36 * scale));
            foreach (Control button in footer.Controls)
                if (button.MinimumSize != size) button.MinimumSize = size;
        }
        var taskHeight = (int)Math.Round(38 * scale);
        foreach (var button in new[] { install, prepare, pluginOnly, welcomeManager })
        {
            var minimum = new Size(0, taskHeight);
            if (button.MinimumSize != minimum) button.MinimumSize = minimum;
            if (!button.AutoSize && button.Height != taskHeight) button.Height = taskHeight;
            button.TextAlign = ContentAlignment.MiddleLeft;
            button.Padding = new Padding((int)Math.Round(10 * scale), 0, (int)Math.Round(10 * scale), 0);
        }
        FitLicensePage();
        UpdateProgressGuide();
    }

    private void TrackButtonStates(Control parent)
    {
        foreach (Control child in parent.Controls)
        {
            if (child is Button button)
                button.EnabledChanged += (_, _) => StyleButton(button, IsPrimaryAction(button));
            TrackButtonStates(child);
        }
    }

    private bool IsPrimaryAction(Button button) =>
        button == next || button == install || button == files && !completeSources;

    private void ApplyAppearance()
    {
        var system = UseSystemColors;
        BackColor = system ? SystemColors.Window : Paper;
        ForeColor = system ? SystemColors.WindowText : Ink;
        ApplyChildren(this);
        if (footer is not null) footer.BackColor = system ? SystemColors.Control : FooterPaper;
        if (footerBar is not null) footerBar.BackColor = system ? SystemColors.Control : FooterPaper;
        ApplyLicenseAppearance();
        ApplyCompletionAppearance();
        status.BackColor = system ? SystemColors.Window : SelectedPaper;
        UpdateProgressGuide();
        StyleBankResults();

        void ApplyChildren(Control parent)
        {
            foreach (Control child in parent.Controls)
            {
                switch (child)
                {
                    case CaseArtwork:
                        continue;
                    case Button button:
                        StyleButton(button, IsPrimaryAction(button));
                        break;
                    case TextBox field:
                        field.BackColor = system ? SystemColors.Window : FieldPaper;
                        field.ForeColor = ForeColor;
                        break;
                    default:
                        if (child is not RadioButton and not CheckBox and not ComboBox and not ProgressBar)
                            child.BackColor = BackColor;
                        child.ForeColor = ForeColor;
                        break;
                }
                ApplyChildren(child);
            }
        }
    }

    private void StyleBankResults()
    {
        var system = UseSystemColors;
        for (var i = 0; i < bankStatus.Length; ++i)
        {
            var label = bankStatus[i];
            label.Font = label.Text == "Not checked" ? Font : emphasis;
            label.ForeColor = system ? SystemColors.WindowText : label.Text switch
            {
                "Verified" => Ink,
                "Not checked" => MutedInk,
                _ => Primary,
            };
        }
    }

    private void StyleButton(Button button, bool primary = false)
    {
        var system = UseSystemColors;
        button.FlatStyle = system ? FlatStyle.System : FlatStyle.Flat;
        button.UseVisualStyleBackColor = system;
        if (system)
        {
            button.ResetForeColor();
            button.ResetBackColor();
            return;
        }
        button.BackColor = !button.Enabled ? FooterPaper : primary ? Primary : FieldPaper;
        button.ForeColor = !button.Enabled ? MutedInk : primary ? Color.White : Ink;
        button.FlatAppearance.BorderColor = !button.Enabled ? Color.FromArgb(209, 197, 181) : primary ? Primary : Edge;
        button.FlatAppearance.MouseOverBackColor = primary && button.Enabled
            ? Color.FromArgb(134, 63, 35) : SelectedPaper;
        button.FlatAppearance.MouseDownBackColor = primary && button.Enabled
            ? Color.FromArgb(87, 39, 20) : FooterPaper;
    }

    private void UpdateProgressGuide()
    {
        var route = SoundSteps;
        var index = Array.FindIndex(route, item => item.Page == step);
        var numbered = task != TaskKind.PluginOnly && index >= 0;
        var scale = previewLayoutScale > 0 ? previewLayoutScale : DeviceDpi / 96f;
        var compact = content.ClientSize.Width / scale < 585;
        guide.Visible = numbered && !compact;
        compactGuide.Visible = numbered && compact;
        if (!numbered) return;
        var system = UseSystemColors;
        compactGuide.Font = emphasis;
        compactGuide.Text = $"Step {index + 1} of {route.Length}  ·  {route[index].Name}";
        compactGuide.BackColor = system ? SystemColors.Highlight : SelectedPaper;
        compactGuide.ForeColor = system ? SystemColors.HighlightText : Ink;
        var guideWidth = content.ClientSize.Width - 12 - guide.Margin.Horizontal;
        var guideWidths = audioWarhol.Checked ? WarholGuideWidths : StandardGuideWidths;
        guide.SuspendLayout();
        for (var i = 0; i < stepLabels.Length; ++i)
        {
            var label = stepLabels[i];
            var onRoute = i < route.Length;
            var width = guideWidths[i];
            var column = guide.ColumnStyles[i];
            column.SizeType = onRoute ? SizeType.Percent : SizeType.Absolute;
            column.Width = width;
            label.Visible = onRoute;
            if (!onRoute) continue;
            var selected = i == index;
            label.MaximumSize = new Size(Math.Max(1, guideWidth * width / 100 - 6), 0);
            label.Text = $"{i + 1}. {route[i].Name}";
            label.AccessibleName = $"Step {i + 1} of {route.Length}, {route[i].Name}" +
                (selected ? ", current step" : "");
            label.Font = selected ? emphasis : Font;
            label.BackColor = system ? (selected ? SystemColors.Highlight : SystemColors.Window)
                                     : (selected ? SelectedPaper : FooterPaper);
            label.ForeColor = system ? (selected ? SystemColors.HighlightText : SystemColors.WindowText)
                                     : (selected ? Ink : MutedInk);
        }
        guide.ResumeLayout(true);
    }

    protected override void OnSystemColorsChanged(EventArgs e)
    {
        base.OnSystemColorsChanged(e);
        if (footer is null) return;
        ApplyAppearance();
        FitInstrumentCase();
    }

    private static void ApplyArchiveIcon(Form window)
    {
        using var stream = typeof(Wizard).Assembly.GetManifestResourceStream("QndSetup.Art.archive-seal.ico");
        if (stream is null) return;
        var icon = new Icon(stream);
        window.Icon = icon;
        window.Disposed += (_, _) => icon.Dispose();
    }

    private sealed class CaseArtwork : Control
    {
        private readonly Image? side = Load("instrument-case-side.png");
        private readonly Image? compact = Load("instrument-case-compact.png");
        private readonly Image? archiveSeal = Load("archive-seal-256.png");
        private bool isCompact;
        private bool isPlain;

        internal CaseArtwork()
        {
            Dock = DockStyle.Fill;
            Margin = Padding.Empty;
            TabStop = false;
            AccessibleRole = AccessibleRole.None;
            SetStyle(ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        }

        internal void SetLayout(bool compactLayout, bool plainLayout)
        {
            isCompact = compactLayout;
            isPlain = plainLayout;
            Invalidate();
        }

        private static Image? Load(string name)
        {
            using var stream = typeof(Wizard).Assembly.GetManifestResourceStream("QndSetup.Art." + name);
            if (stream is null) return null;
            using var decoded = Image.FromStream(stream);
            return new Bitmap(decoded);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            if (isPlain)
            {
                e.Graphics.Clear(BackColor);
                var x = Height * 2 / 3;
                if (archiveSeal is not null)
                {
                    var size = Math.Max(1, Height * 3 / 4);
                    e.Graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
                    e.Graphics.DrawImage(archiveSeal, new Rectangle(x, (Height - size) / 2, size, size));
                    x += size + Height / 4;
                }
                TextRenderer.DrawText(e.Graphics, "ROMnézia QnD Setup", Font,
                    new Rectangle(x, 0, Math.Max(0, Width - x), Height), ForeColor,
                    TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
                return;
            }
            e.Graphics.Clear(Color.FromArgb(32, 33, 36));
            var image = isCompact ? compact : side;
            if (image is null || ClientSize.Width == 0 || ClientSize.Height == 0) return;

            // The compact render is left-anchored to protect the wordmark.
            var scale = isCompact ? (float)Height / image.Height
                : Math.Max((float)Width / image.Width, (float)Height / image.Height);
            var width = isCompact ? Math.Max(Width, image.Width * scale) : image.Width * scale;
            var height = image.Height * scale;
            e.Graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
            using var attributes = new ImageAttributes();
            attributes.SetWrapMode(WrapMode.TileFlipXY);
            var bounds = Rectangle.Round(new RectangleF(isCompact ? 0 : (Width - width) / 2, (Height - height) / 2,
                width, height));
            e.Graphics.DrawImage(image, bounds, 0, 0, image.Width, image.Height, GraphicsUnit.Pixel, attributes);

            if (archiveSeal is not null)
            {
                // Anchor to the engraved wordmark in the Blender render. Keep the
                // seal square even when the compact banner stretches horizontally.
                var center = isCompact ? new PointF(589, 74) : new PointF(218, 447);
                var size = (isCompact ? 88 : 116) * scale;
                var x = bounds.X + center.X * bounds.Width / image.Width;
                var y = bounds.Y + center.Y * bounds.Height / image.Height;
                var sealBounds = Rectangle.Round(new RectangleF(x - size / 2, y - size / 2, size, size));
                e.Graphics.DrawImage(archiveSeal, sealBounds, 0, 0, archiveSeal.Width, archiveSeal.Height,
                                     GraphicsUnit.Pixel, attributes);
            }
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing) { side?.Dispose(); compact?.Dispose(); archiveSeal?.Dispose(); }
            base.Dispose(disposing);
        }
    }
}
