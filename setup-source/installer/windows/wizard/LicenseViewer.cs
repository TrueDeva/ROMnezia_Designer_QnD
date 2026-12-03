using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;

namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    internal sealed class LicenseViewer : SetupUtilityDialog
    {
        private sealed record Document(string Title, string Path, string Group, string License = "",
                                       string Credit = "");

        private static readonly Document SoftwareLicense =
            new("ROMnézia QnD", "support/docs/licenses/LICENSE", "Application", "AGPL-3.0-only");

        private static readonly Document[] ComponentNotices =
        [
            new("NSIS · zlib/libpng", "notices/NSIS-Notice.txt", "Setup and runtimes"),
            new("Third-party library notices", "support/docs/licenses/Third-Party-Library-Notices.txt", "Libraries and references"),
            new("JUCE", "support/docs/licenses/JUCE-LICENSE.md", "Libraries and references", "Included license",
                "Application framework"),
            new("Setup preparation engine", "support/docs/licenses/Setup-Projector-Notices.md", "Setup and runtimes"),
            new(".NET license", "notices/dotnet-license.txt", "Setup and runtimes"),
            new(".NET third-party notices", "notices/dotnet-third-party.txt", "Setup and runtimes"),
            new("Windows Desktop runtime", "notices/windowsdesktop-license.txt", "Setup and runtimes"),
            new("Python runtime", "runtime/LICENSE.txt", "Setup and runtimes"),
            new("NumPy", "runtime/Lib/site-packages/numpy-1.26.4.dist-info/LICENSE.txt", "Setup and runtimes"),
            new("NumPy random algorithms", "runtime/Lib/site-packages/numpy/random/LICENSE.md", "Setup and runtimes"),
            new("NumPy random headers", "runtime/Lib/site-packages/numpy/core/include/numpy/random/LICENSE.txt", "Setup and runtimes"),
            new("NumPy masked arrays", "runtime/Lib/site-packages/numpy/ma/LICENSE", "Setup and runtimes"),
            new("Fraunces typeface", "notices/fraunces-OFL.txt", "Typefaces", "OFL-1.1"),
            new("EmuSC · GNU GPL", "support/docs/licenses/EMUSC-COPYING", "Libraries and references"),
            new("EmuSC · GNU LGPL", "support/docs/licenses/EMUSC-COPYING.LESSER", "Libraries and references"),
            new("Munt · GNU GPL", "support/docs/licenses/MUNT-COPYING.txt", "Libraries and references"),
            new("Munt · GNU LGPL", "support/docs/licenses/MUNT-COPYING.LESSER.txt", "Libraries and references",
                "LGPL-2.1-or-later", "LA Tones playback"),
            new("Munt · SHA-1 notice", "support/docs/licenses/Munt-SHA1-Notice.txt", "Libraries and references"),
            new("QnD authored effects", "support/docs/licenses/QnD-Authored-Effects-MIT.txt", "Libraries and references", "MIT"),
            new("Tabula Sonora specification", "support/docs/licenses/TabulaSonora-spec-BSD-3-Clause.txt",
                "Libraries and references", "BSD-3-Clause", "Tabula Sonora contributors · Studio Bank parameter equations"),
            new("MooD-X PSX notice", "support/docs/licenses/MooD-X-PSX.txt", "Libraries and references")
        ];

        private readonly string bundleRoot;
        private readonly bool compactArtwork;
        private readonly float previewScale;
        private readonly Document[] availableNotices;
        private readonly Dictionary<Document, TreeNode> documentNodes = [];
        private readonly FlowLayoutPanel navigation = new()
        {
            Dock = DockStyle.Fill, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Margin = Padding.Empty, WrapContents = false
        };
        private readonly Button toggleIndex = DialogAction("All notices");
        private readonly Panel content = new() { Dock = DockStyle.Fill, Margin = Padding.Empty };
        private readonly TreeView index = new()
        {
            AccessibleName = "License documents", HideSelection = false, DrawMode = TreeViewDrawMode.OwnerDrawAll,
            ShowLines = false, FullRowSelect = true
        };
        private readonly Panel readerWell = new() { Margin = Padding.Empty };
        private readonly TableLayoutPanel reader = new()
        {
            RowCount = 4, ColumnCount = 1, Margin = Padding.Empty
        };
        private readonly Label license = LabelFor("");
        private readonly Label credit = LabelFor("");
        private readonly RichTextBox body = new()
        {
            Dock = DockStyle.Fill, Margin = Padding.Empty, BorderStyle = BorderStyle.None, ReadOnly = true,
            WordWrap = true, ScrollBars = RichTextBoxScrollBars.Vertical, DetectUrls = false, HideSelection = false
        };
        private readonly FlowLayoutPanel footer = new()
        {
            AutoSize = true, Dock = DockStyle.Fill, FlowDirection = FlowDirection.RightToLeft,
            Padding = new Padding(0, 8, 0, 0), Margin = Padding.Empty, WrapContents = false
        };
        private readonly Button copy = DialogAction("Copy text");
        private readonly Button close = DialogAction("Close");
        private readonly Label status = LabelFor("");
        private readonly Label title;
        private Document? selected;
        private bool compact;
        private bool showingIndex;
        private string original = "";

        internal string DocumentText => original;
        internal string DocumentTitle => selected?.Title ?? "License documents";
        internal string ReadingText => body.Text;
        internal IReadOnlyList<string> NoticeTitles => availableNotices.Select(document => document.Title).ToArray();
        internal bool CompactIndexVisible => compact && showingIndex;

        internal LicenseViewer(string bundleRoot, bool showThirdParty, bool highContrast = false, bool compact = false,
                               float previewScale = 0)
            : base("ROMnézia QnD · License and notices", compact ? new Size(548, 408) : new Size(800, 524),
                   highContrast, previewScale)
        {
            this.bundleRoot = bundleRoot;
            compactArtwork = compact;
            this.previewScale = previewScale;
            availableNotices = ComponentNotices.Where(document => File.Exists(Path.Combine(bundleRoot, document.Path))).ToArray();

            ApplyArchiveIcon(this);
            close.DialogResult = DialogResult.Cancel;
            CancelButton = close;

            title = Heading("");
            title.AutoEllipsis = false;
            reader.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            for (var row = 0; row < 3; ++row)
                reader.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            reader.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            license.Margin = new Padding(0, 0, 0, 3);
            credit.Margin = new Padding(0, 0, 0, 8);
            reader.Controls.Add(license, 0, 0);
            reader.Controls.Add(title, 0, 1);
            reader.Controls.Add(credit, 0, 2);
            reader.Controls.Add(body, 0, 3);
            readerWell.Controls.Add(reader);

            navigation.Controls.Add(toggleIndex);
            toggleIndex.Click += (_, _) => ToggleCompactIndex();
            content.Controls.Add(index);
            content.Controls.Add(readerWell);
            content.ClientSizeChanged += (_, _) => FitContent();
            readerWell.ClientSizeChanged += (_, _) => FitReader();
            index.AfterSelect += (_, eventArgs) =>
            {
                if (!this.compact && eventArgs.Node?.Tag is Document document)
                    SelectDocument(document);
            };
            index.NodeMouseClick += (_, eventArgs) =>
            {
                if (this.compact && eventArgs.Node?.Tag is Document document)
                {
                    index.SelectedNode = eventArgs.Node;
                    ActivateDocument(document);
                }
            };
            index.KeyDown += (_, eventArgs) =>
            {
                if (eventArgs.KeyCode == Keys.Enter && index.SelectedNode?.Tag is Document document)
                {
                    ActivateDocument(document);
                    eventArgs.SuppressKeyPress = true;
                }
            };
            index.DrawNode += DrawIndexNode;

            copy.Click += (_, _) =>
            {
                try
                {
                    Clipboard.SetText(original);
                    status.Text = "Copied";
                }
                catch (ExternalException)
                {
                    status.Text = "Clipboard unavailable";
                }
            };
            status.Anchor = AnchorStyles.Left;
            footer.Controls.AddRange([close, copy, status]);
            var layout = new TableLayoutPanel
            {
                Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Padding = new Padding(14, 12, 14, 10),
                ColumnStyles = { new ColumnStyle(SizeType.Percent, 100) },
                RowStyles = { new RowStyle(SizeType.AutoSize), new RowStyle(SizeType.Percent, 100), new RowStyle(SizeType.AutoSize) }
            };
            layout.Controls.Add(navigation, 0, 0);
            layout.Controls.Add(content, 0, 1);
            layout.Controls.Add(footer, 0, 2);
            Controls.Add(layout);

            AddIndexGroup(SoftwareLicense.Group, [SoftwareLicense]);
            foreach (var group in new[] { "Libraries and references", "Setup and runtimes", "Typefaces" })
                AddIndexGroup(group, availableNotices.Where(notice => notice.Group == group));
            selected = showThirdParty ? availableNotices.FirstOrDefault() ?? SoftwareLicense : SoftwareLicense;
            index.SelectedNode = documentNodes[selected];
            SelectDocument(selected);
        }

        protected override void OnLoad(EventArgs e)
        {
            base.OnLoad(e);
            ApplyReaderPalette();
            FitContent();
            index.ExpandAll();
            index.SelectedNode?.EnsureVisible();
            body.Select(0, 0);
            ActiveControl = body;
        }

        protected override void OnSystemColorsChanged(EventArgs e)
        {
            base.OnSystemColorsChanged(e);
            ApplyReaderPalette();
        }

        private int Px(int value) => (int)Math.Round(value * (previewScale > 0 ? previewScale : DeviceDpi / 96f));

        private void AddIndexGroup(string label, IEnumerable<Document> documents)
        {
            var group = new TreeNode(label);
            foreach (var notice in documents)
            {
                var node = new TreeNode(notice.Title) { Tag = notice };
                group.Nodes.Add(node);
                documentNodes.Add(notice, node);
            }
            if (group.Nodes.Count == 0)
                return;
            index.Nodes.Add(group);
        }

        private void FitContent()
        {
            if (content.ClientSize.Width == 0)
                return;
            compact = compactArtwork || content.ClientSize.Width < Px(630);
            navigation.Visible = compact;
            toggleIndex.Text = showingIndex ? "Back to document" : "All notices";
            index.Visible = !compact || showingIndex;
            readerWell.Visible = !compact || !showingIndex;
            copy.Visible = !compact || !showingIndex;
            copy.Enabled = original.Length != 0;
            var indexWidth = compact ? content.ClientSize.Width : Px(230);
            index.SetBounds(0, 0, indexWidth, content.ClientSize.Height);
            var readerLeft = compact ? 0 : indexWidth + Px(12);
            readerWell.SetBounds(readerLeft, 0, Math.Max(0, content.ClientSize.Width - readerLeft), content.ClientSize.Height);
        }

        private void FitReader()
        {
            var width = Math.Min(readerWell.ClientSize.Width, Px(620));
            var padding = Px(12);
            reader.SetBounds((readerWell.ClientSize.Width - width) / 2, 0, width, readerWell.ClientSize.Height);
            reader.Padding = new Padding(padding, padding, padding, padding / 2);
            foreach (var label in new[] { license, title, credit })
                label.MaximumSize = new Size(Math.Max(1, width - padding * 2), 0);
        }

        internal void ToggleCompactIndex()
        {
            if (!compact)
                return;
            showingIndex = !showingIndex;
            FitContent();
            if (showingIndex)
            {
                index.SelectedNode = selected is null ? null : documentNodes[selected];
                index.SelectedNode?.EnsureVisible();
                index.Focus();
            }
            else
            {
                body.Focus();
            }
        }

        internal bool OpenNotice(string title)
        {
            var notice = availableNotices.FirstOrDefault(document => document.Title == title);
            if (notice is null)
                return false;
            index.SelectedNode = documentNodes[notice];
            ActivateDocument(notice);
            return true;
        }

        private void ActivateDocument(Document document)
        {
            SelectDocument(document);
            showingIndex = false;
            FitContent();
            body.Focus();
        }

        private void DrawIndexNode(object? sender, DrawTreeNodeEventArgs args)
        {
            if (args.Node is not { } node)
                return;
            var area = new Rectangle(Px(2), args.Bounds.Y, Math.Max(0, index.ClientSize.Width - Px(4)), args.Bounds.Height);

            var document = node.Tag as Document;
            var active = document is not null && document == selected;
            var focus = index.Focused && node == index.SelectedNode;
            var background = active ? (SystemPalette ? SystemColors.Highlight : SelectedPaper) : index.BackColor;
            var foreground = active && SystemPalette ? SystemColors.HighlightText
                : document is null && !SystemPalette ? MutedInk : index.ForeColor;
            using var fill = new SolidBrush(background);
            args.Graphics.FillRectangle(fill, area);
            if (active && !SystemPalette)
            {
                using var accent = new SolidBrush(Primary);
                args.Graphics.FillRectangle(accent, area.X, area.Y + Px(2), Px(2), Math.Max(1, area.Height - Px(4)));
            }
            var textArea = Rectangle.FromLTRB(area.X + Px(25), area.Y, area.Right - Px(5), area.Bottom);
            if (document is null)
            {
                var disclosure = new Rectangle(area.X + Px(4), area.Y, Px(17), area.Height);
                TextRenderer.DrawText(args.Graphics, node.IsExpanded ? "−" : "+", index.Font, disclosure, foreground,
                                      TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter | TextFormatFlags.NoPadding);
            }
            TextRenderer.DrawText(args.Graphics, node.Text, index.Font, textArea, foreground,
                                  TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine
                                  | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix);
            if (focus)
                ControlPaint.DrawFocusRectangle(args.Graphics, area, foreground, background);
        }

        private void ApplyReaderPalette()
        {
            index.BackColor = SystemPalette ? SystemColors.Window : Paper;
            index.ForeColor = SystemPalette ? SystemColors.WindowText : Ink;
            readerWell.BackColor = body.BackColor = SystemPalette ? SystemColors.Window : FieldPaper;
            body.ForeColor = SystemPalette ? SystemColors.WindowText : Ink;
            license.ForeColor = SystemPalette ? SystemColors.WindowText : Primary;
            credit.ForeColor = SystemPalette ? SystemColors.WindowText : MutedInk;
            footer.BackColor = SystemPalette ? SystemColors.Control : FooterPaper;
            index.ItemHeight = Px(25);
            index.Invalidate();
            RenderDocument();
        }

        private void SelectDocument(Document document)
        {
            selected = document;
            try { original = File.ReadAllText(Path.Combine(bundleRoot, document.Path)); }
            catch (IOException) { original = ""; }
            catch (UnauthorizedAccessException) { original = ""; }

            title.Text = document.Title;
            license.Text = document.License;
            license.Visible = document.License.Length != 0;
            credit.Text = document.Credit;
            credit.Visible = document.Credit.Length != 0;
            body.AccessibleName = document.Title;
            copy.Enabled = original.Length != 0;
            status.Text = "";
            index.Invalidate();
            RenderDocument();
        }

        private void RenderDocument()
        {
            if (selected is null)
                return;
            // System message-box labels remain compact. Give long prose a slightly larger reading size.
            body.Rtf = FormatDocument(original.Length == 0 ? "The bundled license file is unavailable." : original,
                                      selected, body.Font.SizeInPoints * 7f / 6f, body.ForeColor);
            body.Select(0, 0);
            body.ScrollToCaret();
        }

        private static readonly Regex MarkdownLink = new(@"\[([^\]]+)\]\(([^)\s]+)\)", RegexOptions.CultureInvariant);
        private static readonly Regex MarkdownHeading = new(@"^#{1,6}\s+(.+)$", RegexOptions.CultureInvariant);
        private static readonly Regex ListItem = new(@"^(\d{1,3}[.)]|[a-z]\))\s+(.+)$", RegexOptions.CultureInvariant);
        private static readonly Regex PlainHeading = new(
            @"^(?:GNU (?:AFFERO |LESSER |LIBRARY )?GENERAL PUBLIC LICENSE|BSD 3-Clause License|SIL OPEN FONT LICENSE.*|Preamble|Terms and Conditions|End of Terms and Conditions|No Warranty|How to Apply These Terms to Your New (?:Programs|Libraries)|Definitions|Permission & Conditions|Termination|Disclaimer)$",
            RegexOptions.CultureInvariant | RegexOptions.IgnoreCase);

        private static string FormatDocument(string text, Document document, float pointSize, Color foreground)
        {
            var markdown = document.Path.EndsWith(".md", StringComparison.OrdinalIgnoreCase);
            var isAgpl = document == SoftwareLicense;
            var size = (int)Math.Round(pointSize * 2);
            var rtf = new StringBuilder(@"{\rtf1\ansi\deff0{\fonttbl{\f0 Segoe UI;}}{\colortbl ;")
                .Append(@"\red").Append(foreground.R).Append(@"\green").Append(foreground.G)
                .Append(@"\blue").Append(foreground.B).Append(@";}\viewkind4\uc1");
            var pending = new StringBuilder();
            var marker = "";

            string Display(string line) => markdown ? MarkdownLink.Replace(line, "$1") : line;

            void Paragraph(string line, bool heading = false, string prefix = "")
            {
                rtf.Append(@"\pard\cf1\sb0\sl295\slmult1\fs").Append(heading ? size + 2 : size);
                if (heading)
                    rtf.Append(@"\b\sa100");
                else if (prefix.Length != 0)
                {
                    var nested = prefix.Length > 1 && char.IsAsciiLetterLower(prefix[0]);
                    rtf.Append(nested ? @"\li490\tx490\fi-310\sa55" : @"\li320\tx320\fi-320\sa55");
                }
                else
                    rtf.Append(@"\sa135");
                rtf.Append(' ');
                if (prefix.Length != 0)
                {
                    AppendRtf(rtf, prefix);
                    rtf.Append(@"\tab ");
                }
                AppendRtf(rtf, Display(line));
                rtf.Append(heading ? @"\b0\par " : @"\par ");
            }

            void Flush()
            {
                if (pending.Length != 0)
                    Paragraph(pending.ToString(), prefix: marker);
                pending.Clear();
                marker = "";
            }

            var lines = text.ReplaceLineEndings("\n").Replace('\f', '\n').Split('\n');
            for (var i = 0; i < lines.Length; ++i)
            {
                var line = lines[i].Trim();
                if (line.Length == 0)
                {
                    Flush();
                    continue;
                }

                var mdHeading = markdown ? MarkdownHeading.Match(line) : Match.Empty;
                var item = ListItem.Match(line);
                var standaloneNumber = isAgpl && item.Success && char.IsAsciiDigit(item.Groups[1].Value[0])
                    && lines[i].StartsWith("  ", StringComparison.Ordinal) && lines[i][2] != ' '
                    && (i == 0 || string.IsNullOrWhiteSpace(lines[i - 1]))
                    && (i + 1 == lines.Length || string.IsNullOrWhiteSpace(lines[i + 1]));
                if (mdHeading.Success || standaloneNumber || PlainHeading.IsMatch(line))
                {
                    Flush();
                    Paragraph(mdHeading.Success ? mdHeading.Groups[1].Value : line, heading: true);
                }
                else if (line.StartsWith("Version ", StringComparison.Ordinal) || line.StartsWith("Copyright ", StringComparison.Ordinal))
                {
                    Flush();
                    Paragraph(line);
                }
                else if (markdown && line.StartsWith("- ", StringComparison.Ordinal))
                {
                    Flush();
                    marker = "•";
                    pending.Append(line.AsSpan(2));
                }
                else if (item.Success && (!isAgpl || char.IsAsciiLetterLower(item.Groups[1].Value[0])))
                {
                    Flush();
                    marker = item.Groups[1].Value;
                    pending.Append(item.Groups[2].Value);
                }
                else if (markdown && line.StartsWith('|') && line.EndsWith('|'))
                {
                    Flush();
                    if (line.Any(char.IsLetterOrDigit))
                        Paragraph(string.Join("  ·  ", line.Trim('|').Split('|').Select(cell => cell.Trim())));
                }
                else if (!line.All(character => character == '-'))
                {
                    if (pending.Length != 0)
                        pending.Append(' ');
                    pending.Append(line);
                }
            }
            Flush();
            return rtf.Append('}').ToString();
        }

        private static void AppendRtf(StringBuilder rtf, string text)
        {
            foreach (var character in text)
            {
                if (character is '\\' or '{' or '}')
                    rtf.Append('\\').Append(character);
                else if (character > 127)
                    rtf.Append(@"\u").Append(unchecked((short)character)).Append('?');
                else
                    rtf.Append(character);
            }
        }
    }
}
