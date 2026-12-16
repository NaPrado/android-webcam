using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;

namespace PhoneWebcam;

/// <summary>Iconos dibujados en tiempo de ejecucion (camara sobre circulo).</summary>
internal static class AppIcon
{
    [DllImport("user32.dll")]
    private static extern bool DestroyIcon(IntPtr handle);

    public static Icon Create(bool active, int size = 32)
    {
        using var bmp = new Bitmap(size, size);
        using (var g = Graphics.FromImage(bmp))
        {
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.Clear(Color.Transparent);
            float s = size / 32f;
            using var bg = new SolidBrush(active ? Color.FromArgb(46, 160, 67) : Color.FromArgb(21, 101, 192));
            g.FillEllipse(bg, 0, 0, size - 1, size - 1);
            using var white = new SolidBrush(Color.White);
            using (var body = RoundedRect(new RectangleF(6 * s, 10 * s, 15 * s, 12 * s), 2.5f * s))
                g.FillPath(white, body);
            g.FillPolygon(white, [new PointF(21 * s, 14 * s), new PointF(27 * s, 10.5f * s),
                                  new PointF(27 * s, 21.5f * s), new PointF(21 * s, 18 * s)]);
            using var lens = new SolidBrush(active ? Color.FromArgb(46, 160, 67) : Color.FromArgb(21, 101, 192));
            g.FillEllipse(lens, 10.5f * s, 13 * s, 6 * s, 6 * s);
        }
        IntPtr h = bmp.GetHicon();
        using var tmp = Icon.FromHandle(h);
        var icon = (Icon)tmp.Clone();
        DestroyIcon(h);
        return icon;
    }

    private static GraphicsPath RoundedRect(RectangleF r, float radius)
    {
        var p = new GraphicsPath();
        float d = radius * 2;
        p.AddArc(r.X, r.Y, d, d, 180, 90);
        p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
        p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
        p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
        p.CloseFigure();
        return p;
    }
}
