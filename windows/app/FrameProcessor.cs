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

    public int SourceWidth { get; set; }
    public int SourceHeight { get; set; }

    public FrameProcessor()
    {
        _g = Graphics.FromImage(_canvas);
        _g.InterpolationMode = InterpolationMode.Bilinear;
        _g.PixelOffsetMode = PixelOffsetMode.HighSpeed;
        _g.CompositingMode = CompositingMode.SourceCopy;
        _g.CompositingQuality = CompositingQuality.HighSpeed;
        _g.SmoothingMode = SmoothingMode.None;
    }

    /// <summary>Procesa un frame JPEG. Devuelve el lienzo compuesto (no hacer Dispose).</summary>
    public Bitmap ProcessJpeg(byte[] jpeg, int length, int rotation)
    {
        using var ms = new MemoryStream(jpeg, 0, length, writable: false);
        using var img = (Bitmap)Image.FromStream(ms, useEmbeddedColorManagement: false, validateImageData: false);
        return Process(img, rotation);
    }

    /// <summary>
    /// Rota (segun el celular + rotacion extra), espeja y escala la imagen al lienzo de salida
    /// y la convierte a NV12. No modifica img. Devuelve el lienzo (no hacer Dispose).
    /// </summary>
    public Bitmap Process(Bitmap img, int rotation)
    {
        int rot = ((rotation + ExtraRotation) % 360 + 360) % 360;
        bool swap = rot == 90 || rot == 270;
        int outW = swap ? img.Height : img.Width; // tamano ya rotado
        int outH = swap ? img.Width : img.Height;
        SourceWidth = outW;
        SourceHeight = outH;

        float scale = Fill
            ? Math.Max((float)W / outW, (float)H / outH)
            : Math.Min((float)W / outW, (float)H / outH);
        float dw = img.Width * scale, dh = img.Height * scale; // en el espacio de la imagen sin rotar

        if (!Fill || outW * scale < W - 0.5f || outH * scale < H - 0.5f) _g.Clear(Color.Black);

        // Orden aplicado a cada punto: rotar -> espejar -> trasladar al centro.
        _g.ResetTransform();
        _g.TranslateTransform(W / 2f, H / 2f);
        if (Mirror) _g.ScaleTransform(-1, 1);
        if (rot != 0) _g.RotateTransform(rot);
        _g.DrawImage(img, new RectangleF(-dw / 2f, -dh / 2f, dw, dh));
        _g.ResetTransform();

        ConvertToNv12();
        return _canvas;
    }

    // BGRA -> NV12 (BT.601, rango limitado; lo mismo que entrega el celular en H.264)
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

                        y0[0] = (byte)(((66 * r00 + 129 * g00 + 25 * b00 + 128) >> 8) + 16);
                        y0[1] = (byte)(((66 * r01 + 129 * g01 + 25 * b01 + 128) >> 8) + 16);
                        y1[0] = (byte)(((66 * r10 + 129 * g10 + 25 * b10 + 128) >> 8) + 16);
                        y1[1] = (byte)(((66 * r11 + 129 * g11 + 25 * b11 + 128) >> 8) + 16);

                        int r = (r00 + r01 + r10 + r11 + 2) >> 2;
                        int g = (g00 + g01 + g10 + g11 + 2) >> 2;
                        int b = (b00 + b01 + b10 + b11 + 2) >> 2;
                        uv[0] = (byte)(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
                        uv[1] = (byte)(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);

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
