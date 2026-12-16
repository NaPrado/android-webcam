using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;

namespace PhoneWebcam;

/// <summary>
/// Decodifica el JPEG del celular, lo rota/espeja/escala a 1280x720 y lo convierte a NV12.
/// </summary>
internal sealed class FrameProcessor : IDisposable
{
    public const int W = SharedFrameWriter.Width;
    public const int H = SharedFrameWriter.Height;

    private readonly Bitmap _canvas = new(W, H, PixelFormat.Format32bppArgb);
    private readonly Graphics _g;
    public byte[] Nv12 { get; } = new byte[SharedFrameWriter.FrameBytes];

    public volatile bool Mirror;
    public volatile bool Fill = true;
    public volatile int ExtraRotation; // 0, 90, 180, 270

    public int SourceWidth { get; private set; }
    public int SourceHeight { get; private set; }

    public FrameProcessor()
    {
        _g = Graphics.FromImage(_canvas);
        _g.InterpolationMode = InterpolationMode.Bilinear;
        _g.PixelOffsetMode = PixelOffsetMode.HighSpeed;
        _g.CompositingMode = CompositingMode.SourceCopy;
        _g.CompositingQuality = CompositingQuality.HighSpeed;
        _g.SmoothingMode = SmoothingMode.None;
    }

    /// <summary>Procesa un frame. Devuelve el lienzo compuesto (no hacer Dispose).</summary>
    public Bitmap Process(byte[] jpeg, int length, int rotation)
    {
        using var ms = new MemoryStream(jpeg, 0, length, writable: false);
        using var img = (Bitmap)Image.FromStream(ms, useEmbeddedColorManagement: false, validateImageData: false);

        int rot = ((rotation + ExtraRotation) % 360 + 360) % 360;
        var rf = rot switch
        {
            90 => Mirror ? RotateFlipType.Rotate90FlipX : RotateFlipType.Rotate90FlipNone,
            180 => Mirror ? RotateFlipType.Rotate180FlipX : RotateFlipType.Rotate180FlipNone,
            270 => Mirror ? RotateFlipType.Rotate270FlipX : RotateFlipType.Rotate270FlipNone,
            _ => Mirror ? RotateFlipType.RotateNoneFlipX : RotateFlipType.RotateNoneFlipNone,
        };
        if (rf != RotateFlipType.RotateNoneFlipNone) img.RotateFlip(rf);

        SourceWidth = img.Width;
        SourceHeight = img.Height;

        float scale = Fill
            ? Math.Max((float)W / img.Width, (float)H / img.Height)
            : Math.Min((float)W / img.Width, (float)H / img.Height);
        float dw = img.Width * scale, dh = img.Height * scale;
        var dest = new RectangleF((W - dw) / 2f, (H - dh) / 2f, dw, dh);

        if (!Fill || dw < W || dh < H) _g.Clear(Color.Black);
        _g.DrawImage(img, dest);

        ConvertToNv12();
        return _canvas;
    }

    // BGRA -> NV12 (BT.709, rango limitado)
    private unsafe void ConvertToNv12()
    {
        var data = _canvas.LockBits(new Rectangle(0, 0, W, H), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        try
        {
            byte* src = (byte*)data.Scan0;
            int stride = data.Stride;
            fixed (byte* dst = Nv12)
            {
                byte* yPlane = dst;
                byte* uvPlane = dst + W * H;
                nint srcP = (nint)src, yP = (nint)yPlane, uvP = (nint)uvPlane;

                Parallel.For(0, H / 2, pair =>
                {
                    byte* s0 = (byte*)srcP + (pair * 2) * stride;
                    byte* s1 = s0 + stride;
                    byte* y0 = (byte*)yP + (pair * 2) * W;
                    byte* y1 = y0 + W;
                    byte* uv = (byte*)uvP + pair * W;

                    for (int x = 0; x < W; x += 2)
                    {
                        int b00 = s0[0], g00 = s0[1], r00 = s0[2];
                        int b01 = s0[4], g01 = s0[5], r01 = s0[6];
                        int b10 = s1[0], g10 = s1[1], r10 = s1[2];
                        int b11 = s1[4], g11 = s1[5], r11 = s1[6];

                        y0[0] = (byte)(((47 * r00 + 157 * g00 + 16 * b00 + 128) >> 8) + 16);
                        y0[1] = (byte)(((47 * r01 + 157 * g01 + 16 * b01 + 128) >> 8) + 16);
                        y1[0] = (byte)(((47 * r10 + 157 * g10 + 16 * b10 + 128) >> 8) + 16);
                        y1[1] = (byte)(((47 * r11 + 157 * g11 + 16 * b11 + 128) >> 8) + 16);

                        int r = (r00 + r01 + r10 + r11 + 2) >> 2;
                        int g = (g00 + g01 + g10 + g11 + 2) >> 2;
                        int b = (b00 + b01 + b10 + b11 + 2) >> 2;
                        uv[0] = (byte)(((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128);
                        uv[1] = (byte)(((112 * r - 102 * g - 10 * b + 128) >> 8) + 128);

                        s0 += 8; s1 += 8; y0 += 2; y1 += 2; uv += 2;
                    }
                });
            }
        }
        finally
        {
            _canvas.UnlockBits(data);
        }
    }

    public void Dispose()
    {
        _g.Dispose();
        _canvas.Dispose();
    }
}
