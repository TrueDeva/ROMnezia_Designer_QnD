using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text.Json;

namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    private RequiredFilesDialog CreateRequiredFilesDialog(JsonElement report) =>
        new(report, UseSystemColors, previewLayoutScale, artworkIsCompact == true, OpenPath);

    private sealed class RequiredFilesDialog : SetupUtilityDialog
    {
        private sealed record ReferenceNote(string[] Details, string Url, string? ExtraUrl = null);
        private sealed record FileDetails(string BankKey, string Status, string Notes);

        private sealed class ChecksumCell : DataGridViewTextBoxCell
        {
            protected override object? GetFormattedValue(object? value, int rowIndex, ref DataGridViewCellStyle cellStyle,
                TypeConverter? valueTypeConverter, TypeConverter? formattedValueTypeConverter, DataGridViewDataErrorContexts context)
            {
                var formatted = base.GetFormattedValue(value, rowIndex, ref cellStyle, valueTypeConverter,
                    formattedValueTypeConverter, context);
                return formatted is string digest && digest.Length > 10 && (context & DataGridViewDataErrorContexts.ClipboardContent) == 0
                    ? $"{digest[..5]}...{digest[^5..]}" : formatted;
            }
        }

        private const string MameRelease = "https://github.com/mamedev/mame/blob/mame0289/src/mame/";
        private const string MameSc88 = "https://github.com/mamedev/mame/blob/107486997aece43113ba04da835e32f6c7497528/src/mame/roland/roland_sc88.cpp";
        private static ReferenceNote ReferenceFor(string bank) => bank switch
        {
            "input" => new([$"On Windows, look for {WindowsGmPath} and check its SHA-256."],
                "https://learn.microsoft.com/windows/uwp/audio-video-camera/midi#using-the-built-in-windows-general-midi-synth",
                "https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/default-sound-sample-sets"),
            "sc55" => new(["MAME lists the five SC-55 v1.21 ROMs.", "Nuked SC-55 lists chip markings and alternate filenames."],
                MameRelease + "roland/roland_sc55.cpp", "https://github.com/nukeykt/Nuked-SC55/blob/master/README.md#install"),
            "mu10" => new(["Both Experimental Oboe ROMs match the MU10 files in MAME."],
                MameRelease + "yamaha/ymmu10.cpp"),
            "mt32" => new(["QnD expects the two MT-32 v1.07 control ROMs interleaved into one file.", "Munt lists the combined file’s hash."],
                MameRelease + "roland/roland_mt32.cpp", "https://github.com/munt/munt/blob/master/mt32emu/src/ROMInfo.cpp"),
            "canvas" => new(["Use the combined SC-88 wave image and Sound Canvas VA 1.1.6 (SCCore.dll).",
                             "Existing license holders can contact Roland Cloud Support."],
                MameSc88, "https://support.roland.com/hc/en-us/articles/30557546290459-Sound-Canvas-VA-Is-it-still-available-for-purchase"),
            _ => new(["Use your original Virtual Sound Canvas 3 media or backup for the driver and three bank files."],
                "https://cdn.roland.com/assets/media/pdf/VSC-MP1_OM.pdf"),
        };

        private static readonly Dictionary<string, (string Name, string Sha1)[]> MameFiles = new(StringComparer.Ordinal)
        {
            ["SC-55/v1.21/control.rom"] = [("roland_r15209363.ic23", "9c17f85e784dc1549ac1f98d457b353393331f6b")],
            ["SC-55/v1.21/cpu.rom"] = [("roland_r15199778_6435328a97f.ic30", "dd01ec54027751c2f2f2e47bbb7a0bf3d1ca8ae2")],
            ["SC-55/v1.21/wave-a.rom"] = [("roland-gss.a_r15209276.ic28", "8cc3c0d7ec0993df81d4ca1970e01a4b0d8d3775")],
            ["SC-55/v1.21/wave-b.rom"] = [("roland-gss.b_r15209277.ic27", "80e6eb130c18c09955551563f78906163c55cc11")],
            ["SC-55/v1.21/wave-c.rom"] = [("roland-gss.c_r15209281.ic26", "7454b817778179806f3f9d1985b3a2ef67ace76f")],
            ["xs289a0.ic07"] = [("xs289a0.ic07", "4c2bb0c53a756d64cf6315b85642cab3b86e39fc")],
            ["xr709a0.ic11"] = [("xr709a0.ic11", "5286b933976f9e3a9ca82523b8d591b616cf9479")],
            ["Roland-LA/MT-32/old-v1.07/control.rom"] =
            [
                ("mt32_1.0.7.ic27.bin (even bytes)", "13f06b38f0d9e0fc050b6503ab777bb938603260"),
                ("mt32_1.0.7.ic26.bin (odd bytes)", "c55e165487d71fa88bd8c5e9c083bc456c1a89aa"),
            ],
            ["Roland-LA/MT-32/old-v1.07/pcm.rom"] = [("r15449121.ic37.bin", "f6b1eebc4b2d200ec6d3d21d51325d5b48c60252")],
            ["SC-88/v1.00/control.bin"] = [("roland_sc88-control-1.04.ic17", "3bc9a68703bd09459283b6b45d01d08feaffb744")],
        };

        // SHA-1 of exact QnD files that have no one-to-one MAME entry.
        private static readonly Dictionary<string, string> OtherSha1 = new(StringComparer.Ordinal)
        {
            ["3229b09b9d7d9f3f4793b0d9b34fe6abc75cfa4a2503c0c90f43ff651ba7f2c0"] = "57145f5f449624a10a357d64c982c6eaa7ebc1d9",
            ["a73a06c23ed38370e58a11fb1b86f7ea4c547061a60d7aa62bae446235fd2dff"] = "b083518fffb7f66b03c23b7eb4f868e62dc5a987",
            ["8112d08d0a847c2308a29cb11217f23f8c3ecaf4127a028ca3b46e7b7debafa1"] = "2ab55a425ff1cca6abf8f5c43c658a9555768a1e",
            ["117e6aa147a96fbde5e10d2caf16c89965acc1e44235fd245992216cc620bdb1"] = "cf9dce5a0cabee06792e884673b8beef806f1aed",
            ["397804c02ec7b1fc57b842fd6a1a331ebf9962404538b57f2c8d01732e6647cb"] = "340ecfee5d97f44874f396270ce12b06385f9e49",
            ["9c37024333e0f7fb26c4be20ad0bf50368fb3baf83ed9719fedbb249abb4d9f2"] = "d58f7fc3ab802b836979d882a358c37af97a808f",
            ["add215cbb6be16d50d589b8743d740a1645baf37d924d2cda7594659ad3f8393"] = "767e0c60c169d3b76854dfd7ceeab53bc6e19c9b",
            ["c3319959859469ada4718d1af6a03bdb5559ad006b728070ef8ac867908bc439"] = "37f42aa1e6873c9a4b60b003c152e013e95ab90c",
        };

        private const string Bullet = "• ";
        private const string MatchHint = Bullet + "A file hash is a fingerprint of the file’s exact contents. Setup checks SHA-256.\n"
            + Bullet + "Extract the files into one folder.\n"
            + Bullet + "Select cells and press Ctrl+C to copy full values.";
        private const string WindowsGmPath = @"%WINDIR%\System32\drivers\gm.dls";
        private readonly Label reference = LabelFor("");
        private readonly Label feedback = LabelFor("");
        private readonly DataGridView grid = new()
        {
            Dock = DockStyle.Fill, ReadOnly = true, RowHeadersVisible = false,
            AllowUserToAddRows = false, AllowUserToDeleteRows = false, AllowUserToResizeRows = false,
            SelectionMode = DataGridViewSelectionMode.CellSelect,
            ClipboardCopyMode = DataGridViewClipboardCopyMode.EnableWithoutHeaderText,
            AccessibleName = "Required files and source references"
        };

        private readonly bool compact;
        private readonly float previewScale;

        internal RequiredFilesDialog(JsonElement report, bool highContrast, float previewScale, bool compact,
                                     Action<string?> open)
            : base("ROMnézia QnD · Required files", compact ? new Size(600, 440) : new Size(955, 555), highContrast, previewScale)
        {
            this.compact = compact;
            this.previewScale = previewScale;
            var layout = new TableLayoutPanel
            {
                Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 7, Padding = new Padding(16, 12, 16, 12)
            };
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            for (var i = 0; i < 4; ++i) layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.Controls.Add(Heading("Required files"), 0, 0);
            var match = LabelFor(MatchHint);
            layout.Controls.Add(match, 0, 1);
            layout.Controls.Add(grid, 0, 2);
            layout.Controls.Add(reference, 0, 3);
            var resourceNote = LabelFor("* Links to archival sites, third-party repair, and forums are not included. QnD community support only.");
            layout.Controls.Add(resourceNote, 0, 4);
            feedback.Visible = false;
            layout.Controls.Add(feedback, 0, 5);
            layout.ClientSizeChanged += (_, _) =>
                match.MaximumSize = reference.MaximumSize = resourceNote.MaximumSize =
                    new Size(Math.Max(1, layout.DisplayRectangle.Width - 12), 0);

            var close = DialogAction("Close");
            close.DialogResult = DialogResult.Cancel;
            var save = DialogAction("Save table…");
            var copy = DialogAction("Copy table");
            var copyGmPath = DialogAction("Copy gm.dls path");
            var footer = Buttons(close, save, copy, copyGmPath);
            footer.FlowDirection = FlowDirection.RightToLeft;
            footer.Margin = new Padding(0, 6, 0, 0);
            layout.Controls.Add(footer, 0, 6);
            Controls.Add(layout);
            CancelButton = close;

            grid.Columns.AddRange(
                new DataGridViewTextBoxColumn { HeaderText = "Soundbank", Frozen = true },
                new DataGridViewTextBoxColumn { HeaderText = "Filename", Frozen = true },
                new DataGridViewLinkColumn { HeaderText = "Resource Link 1", TrackVisitedState = false },
                new DataGridViewLinkColumn { HeaderText = "Resource Link 2", TrackVisitedState = false },
                new DataGridViewTextBoxColumn { HeaderText = "SHA-1", CellTemplate = new ChecksumCell() },
                new DataGridViewTextBoxColumn { HeaderText = "SHA-256", CellTemplate = new ChecksumCell() });

            foreach (var bank in Banks)
            {
                var guide = ReferenceFor(bank.Key);
                foreach (var input in BankInputs(report, bank.Key))
                {
                    var placement = StringProperty(input, "placement") ?? "";
                    var filename = StringProperty(input, "sidecar") ?? StringProperty(input, "filename") ?? "";
                    var sha256 = StringProperty(input, "sha256") ?? "";
                    MameFiles.TryGetValue(placement, out var mame);
                    var sha1 = mame is { Length: 1 } ? mame[0].Sha1 : OtherSha1.GetValueOrDefault(sha256, "");
                    var notes = string.Join("\n", guide.Details.Select(detail => Bullet + detail));
                    if (mame is not null)
                        notes += "\n" + string.Join("\n", mame.Select(item => mame.Length == 1
                            ? $"{Bullet}MAME filename · {item.Name}"
                            : $"{Bullet}MAME · {item.Name} · SHA-1 {item.Sha1}"));
                    var status = StringProperty(input, "status");
                    var studioDll = placement.EndsWith("/SCCore.dll", StringComparison.Ordinal);
                    var primaryLink = studioDll ? guide.ExtraUrl : guide.Url;
                    var extraLink = studioDll
                        ? "https://www.rolandcloud.com/getmedia/6feef0b0-cdb3-49c1-ae10-0406460797ed/SoundCanvasVA-InstallGuide-E.pdf?ext=.pdf"
                        : bank.Key == "canvas" ? null : guide.ExtraUrl;
                    var index = grid.Rows.Add(bank.Name, filename, primaryLink ?? "", extraLink ?? "", sha1, sha256);
                    grid.Rows[index].Tag = new FileDetails(bank.Key, status == "Found" ? "Verified" : status ?? "", notes);
                    foreach (DataGridViewCell cell in grid.Rows[index].Cells)
                        cell.ToolTipText = cell.Value?.ToString() ?? "";
                }
            }

            void OpenResource(int column, int row)
            {
                if (row >= 0 && column >= 0 && grid[column, row] is DataGridViewLinkCell { Value: string url } && url.Length > 0)
                    open(url);
            }
            grid.CellContentClick += (_, args) => OpenResource(args.ColumnIndex, args.RowIndex);
            grid.KeyDown += (_, args) =>
            {
                if (args.KeyCode != Keys.Enter || grid.CurrentCell is not DataGridViewLinkCell cell) return;
                OpenResource(cell.ColumnIndex, cell.RowIndex);
                args.Handled = args.SuppressKeyPress = true;
            };
            grid.CurrentCellChanged += (_, _) => ShowSelectedReference();
            var initial = grid.Rows.Cast<DataGridViewRow>().FirstOrDefault(row => row.Tag is FileDetails { Status: "Missing" or "Wrong version" })
                ?? grid.Rows.Cast<DataGridViewRow>().FirstOrDefault();
            if (initial is not null) grid.CurrentCell = initial.Cells[0];
            ShowSelectedReference();
            copy.Click += (_, _) => CopyText(TableText(), "Table copied.", Clipboard.SetText);
            copyGmPath.Click += (_, _) =>
                CopyText(Environment.ExpandEnvironmentVariables(WindowsGmPath), "gm.dls path copied.", Clipboard.SetText);
            save.Click += (_, _) => SaveRoster();
        }

        protected override void OnLoad(EventArgs args)
        {
            base.OnLoad(args);
            var scale = previewScale > 0 ? previewScale : DeviceDpi / 96f;
            int[] widths = compact ? [106, 122, 85, 85, 81, 81]
                : [178, 176, 165, 165, 110, 110];
            for (var i = 0; i < widths.Length; i++) grid.Columns[i].Width = (int)Math.Round(widths[i] * scale);
            grid.AutoSizeRowsMode = DataGridViewAutoSizeRowsMode.AllCells;
            ApplyTablePalette();
        }

        protected override void OnSystemColorsChanged(EventArgs args)
        {
            base.OnSystemColorsChanged(args);
            ApplyTablePalette();
        }

        private void ApplyTablePalette()
        {
            var system = SystemPalette;
            grid.BackgroundColor = system ? SystemColors.Window : FieldPaper;
            grid.GridColor = system ? SystemColors.ControlDark : Edge;
            grid.EnableHeadersVisualStyles = false;
            grid.ColumnHeadersDefaultCellStyle.BackColor = system ? SystemColors.Control : FooterPaper;
            grid.ColumnHeadersDefaultCellStyle.ForeColor = system ? SystemColors.ControlText : Ink;
            grid.DefaultCellStyle.BackColor = system ? SystemColors.Window : FieldPaper;
            grid.DefaultCellStyle.ForeColor = system ? SystemColors.WindowText : Ink;
            grid.DefaultCellStyle.SelectionBackColor = system ? SystemColors.Highlight : SelectedPaper;
            grid.DefaultCellStyle.SelectionForeColor = system ? SystemColors.HighlightText : Ink;
            foreach (var link in grid.Columns.OfType<DataGridViewLinkColumn>())
            {
                link.LinkColor = system ? SystemColors.HotTrack : Primary;
                link.ActiveLinkColor = system ? SystemColors.HotTrack : Ink;
            }
        }

        private void ShowSelectedReference()
        {
            reference.Text = grid.CurrentRow?.Tag switch
            {
                FileDetails { Status: "" or "Not checked" } file => file.Notes,
                FileDetails file => $"{Bullet}{file.Status}\n{file.Notes}",
                _ => "This release does not contain the preparation files for these sound banks."
            };
        }

        private void CopyText(string value, string success, Action<string> writeText)
        {
            feedback.Visible = true;
            try
            {
                writeText(value);
                feedback.Text = success;
            }
            catch (ExternalException) { feedback.Text = "The clipboard is busy. Try copying again."; }
        }

        private string TableText()
        {
            var headings = string.Join("\t", grid.Columns.Cast<DataGridViewColumn>().Select(column => column.HeaderText));
            var rows = grid.Rows.Cast<DataGridViewRow>().Select(row =>
                string.Join("\t", row.Cells.Cast<DataGridViewCell>().Select(cell => cell.Value)));
            return string.Join(Environment.NewLine, rows.Prepend(headings)) + Environment.NewLine;
        }

        internal void CheckReferencePreview(string key, string expected, string previewFolder)
        {
            var row = grid.Rows.Cast<DataGridViewRow>().First(item => item.Tag is FileDetails file && file.BankKey == key);
            grid.CurrentCell = row.Cells[0];
            var link = row.Cells[2].Value?.ToString() ?? "";
            Require(grid.Rows.Count == 17 && row.Cells[4].Value is string { Length: 40 }
                    && row.Cells[5].Value is string { Length: 64 }
                    && link.StartsWith("https://", StringComparison.Ordinal)
                    && (TableText().Contains(expected, StringComparison.Ordinal) || reference.Text.Contains(expected, StringComparison.Ordinal)),
                "The complete file table must contain its checksums and links.");
            if (key == "input")
            {
                string? copied = null;
                CopyText(TableText(), "Table copied.", text => copied = text);
                Require(copied?.StartsWith("Soundbank\tFilename\tResource Link 1\tResource Link 2\tSHA-1\tSHA-256" + Environment.NewLine,
                            StringComparison.Ordinal) == true
                        && copied.Contains(link, StringComparison.Ordinal), "Copy table must include the reordered headers and full URLs.");
                foreach (var column in new[] { 2, 4, 5 })
                {
                    var cell = row.Cells[column];
                    var fullValue = cell.Value?.ToString() ?? "";
                    grid.ClearSelection();
                    cell.Selected = true;
                    Require(grid.GetClipboardContent()?.GetText(TextDataFormat.UnicodeText) == fullValue,
                        "Copying a resource link or checksum must return its full value.");
                    if (column != 2)
                        Require(Equals(cell.FormattedValue, $"{fullValue[..5]}...{fullValue[^5..]}")
                                && copied!.Contains(fullValue, StringComparison.Ordinal),
                            "Hashes must be shortened for display and copied in full in the table.");
                }
                grid.ClearSelection();
                grid.CurrentCell = row.Cells[0];
                row.Cells[0].Selected = true;
                feedback.Visible = false;
                File.WriteAllText(Path.Combine(previewFolder, "required-files.tsv"), copied!);
            }
        }

        private void SaveRoster()
        {
            using var picker = new SaveFileDialog
            {
                Filter = "Tab-separated values (*.tsv)|*.tsv", FileName = "ROMnezia-QnD-Required-Files.tsv"
            };
            if (picker.ShowDialog(this) != DialogResult.OK) return;
            try { File.WriteAllText(picker.FileName, TableText()); }
            catch (IOException error) { MessageBox.Show(this, error.Message, Text); }
            catch (UnauthorizedAccessException error) { MessageBox.Show(this, error.Message, Text); }
        }
    }
}
