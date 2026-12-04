namespace Romnezia.Setup;

internal sealed partial class Wizard
{
    internal abstract class SetupUtilityDialog : Form
    {
        private readonly Size logicalClientSize;
        private readonly bool forceSystemColors;
        private readonly float previewScale;
        private Font titleFont;
        private Font? previewFont;

        protected bool SystemPalette => forceSystemColors || SystemInformation.HighContrast;

        protected SetupUtilityDialog(string caption, Size clientSize, bool highContrast, float previewScale)
        {
            logicalClientSize = clientSize;
            forceSystemColors = highContrast;
            this.previewScale = previewScale;
            Text = caption;
            Font = SystemFonts.MessageBoxFont;
            titleFont = new Font(Font.FontFamily, 18, FontStyle.Bold);
            AutoScaleMode = AutoScaleMode.Dpi;
            AutoScaleDimensions = new SizeF(96, 96);
            ClientSize = clientSize;
            StartPosition = FormStartPosition.CenterParent;
            ShowInTaskbar = false;
            MinimizeBox = MaximizeBox = false;
        }

        protected Label Heading(string caption) => new()
        {
            Text = caption, AutoSize = true, Font = titleFont, Margin = new Padding(0, 3, 0, 6),
            Anchor = AnchorStyles.Left
        };

        protected static Button DialogAction(string caption) => new()
        {
            Text = caption, AutoSize = true, MinimumSize = new Size(82, 36)
        };

        protected void StyleAction(Button action, bool primary = false)
        {
            action.FlatStyle = SystemPalette ? FlatStyle.System : FlatStyle.Flat;
            action.UseVisualStyleBackColor = SystemPalette;
            action.BackColor = SystemPalette ? SystemColors.Control : primary ? Primary : FieldPaper;
            action.ForeColor = SystemPalette ? SystemColors.ControlText : primary ? Color.White : Ink;
            action.FlatAppearance.BorderColor = Edge;
        }

        protected void ApplyDialogPalette()
        {
            BackColor = SystemPalette ? SystemColors.Window : Paper;
            ForeColor = SystemPalette ? SystemColors.WindowText : Ink;
            ApplyColors(this);
        }

        private void ApplyColors(Control parent)
        {
            foreach (Control control in parent.Controls)
            {
                if (control is Button action)
                    StyleAction(action);
                else if (control is TextBoxBase or ListView or ComboBox)
                {
                    control.BackColor = SystemPalette ? SystemColors.Window : FieldPaper;
                    control.ForeColor = ForeColor;
                }
                ApplyColors(control);
            }
        }

        protected override void OnLoad(EventArgs e)
        {
            base.OnLoad(e);
            var scale = previewScale > 0 ? previewScale : DeviceDpi / 96f;
            var ratio = scale * 96 / DeviceDpi;
            if (previewScale > 0 && Math.Abs(ratio - 1) > .01f)
            {
                Scale(new SizeF(ratio, ratio));
                previewFont = new Font(Font.FontFamily, Font.Size * ratio, Font.Style);
                Font = previewFont;
                var scaledTitle = new Font(titleFont.FontFamily, titleFont.Size * ratio, titleFont.Style);
                ScaleTitle(this, scaledTitle);
                titleFont.Dispose();
                titleFont = scaledTitle;
            }
            ClientSize = new Size((int)Math.Round(logicalClientSize.Width * scale),
                                  (int)Math.Round(logicalClientSize.Height * scale));
            var area = Screen.FromControl(this).WorkingArea;
            Size = new Size(Math.Min(Size.Width, area.Width), Math.Min(Size.Height, area.Height));
            MinimumSize = new Size(Math.Min((int)Math.Round(500 * scale), area.Width),
                                   Math.Min((int)Math.Round(Math.Min(300, logicalClientSize.Height) * scale), area.Height));
            if (Owner is { } owner) Icon = owner.Icon;
            var center = Owner?.Bounds ?? area;
            Location = new Point(Math.Clamp(center.Left + (center.Width - Width) / 2, area.Left, area.Right - Width),
                                 Math.Clamp(center.Top + (center.Height - Height) / 2, area.Top, area.Bottom - Height));
            ApplyDialogPalette();
        }

        private void ScaleTitle(Control parent, Font scaled)
        {
            foreach (Control child in parent.Controls)
            {
                if (ReferenceEquals(child.Font, titleFont)) child.Font = scaled;
                ScaleTitle(child, scaled);
            }
        }

        protected override void OnSystemColorsChanged(EventArgs e)
        {
            base.OnSystemColorsChanged(e);
            ApplyDialogPalette();
        }

        protected override void Dispose(bool disposing)
        {
            base.Dispose(disposing);
            if (disposing)
            {
                titleFont.Dispose();
                previewFont?.Dispose();
            }
        }
    }
}
