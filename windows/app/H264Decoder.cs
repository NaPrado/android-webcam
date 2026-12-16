using System.Runtime.InteropServices;

namespace PhoneWebcam;

/// <summary>
/// Decodificador H.264 (Media Foundation) de PhoneWebcamDecoder.dll. Ademas de decodificar,
/// rota/espeja/escala en C++ directo al NV12 de salida (sin pasar por RGB ni GDI+).
/// </summary>
internal sealed unsafe class H264Decoder : IDisposable
{
    private const string Dll = "PhoneWebcamDecoder.dll";

    [DllImport(Dll, ExactSpelling = true)]
    private static extern int PwcDecoderCreate(out IntPtr handle);

    [DllImport(Dll, ExactSpelling = true)]
    private static extern int PwcDecoderDecode(IntPtr handle, byte* data, uint length,
        int rotation, int mirror, int fill, byte* nv12, uint outW, uint outH,
        byte* preview, out uint srcW, out uint srcH);

    [DllImport(Dll, ExactSpelling = true)]
    private static extern void PwcDecoderDestroy(IntPtr handle);

    private IntPtr _handle;

    public H264Decoder()
    {
        int hr = PwcDecoderCreate(out _handle);
        if (hr < 0) throw new COMException("No se pudo crear el decodificador H.264", hr);
    }

    /// <summary>
    /// Decodifica un paquete y compone el resultado en nv12 (outW x outH).
    /// preview (opcional) recibe BGRA de (outW/2 x outH/2). Devuelve false si todavia no hay frame.
    /// </summary>
    public bool Decode(byte[] data, int length, int rotation, bool mirror, bool fill,
        byte[] nv12, int outW, int outH, byte[]? preview, out int srcW, out int srcH)
    {
        if (_handle == IntPtr.Zero) throw new ObjectDisposedException(nameof(H264Decoder));
        int hr;
        uint w, h;
        fixed (byte* src = data)
        fixed (byte* dst = nv12)
        fixed (byte* pv = preview)
        {
            hr = PwcDecoderDecode(_handle, src, (uint)length, rotation, mirror ? 1 : 0, fill ? 1 : 0,
                dst, (uint)outW, (uint)outH, pv, out w, out h);
        }
        if (hr < 0) throw new COMException($"Error decodificando H.264 (0x{hr:X8})", hr);
        srcW = (int)w;
        srcH = (int)h;
        return hr == 0;
    }

    public void Dispose()
    {
        if (_handle != IntPtr.Zero)
        {
            PwcDecoderDestroy(_handle);
            _handle = IntPtr.Zero;
        }
    }
}
