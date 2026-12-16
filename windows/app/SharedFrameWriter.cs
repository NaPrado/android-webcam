using System.IO.MemoryMappedFiles;

namespace PhoneWebcam;

/// <summary>
/// Escribe frames NV12 en la memoria compartida que lee la fuente de la camara virtual.
/// La memoria la crea la fuente (dentro del servicio Frame Server) cuando alguna app
/// abre la camara, asi que reintentamos abrirla periodicamente.
/// </summary>
internal sealed unsafe class SharedFrameWriter : IDisposable
{
    public const string MapName = @"Global\PhoneWebcamFrames";
    public const int Width = 1280;
    public const int Height = 720;
    public const int FrameBytes = Width * Height * 3 / 2;
    private const int HeaderSize = 64;
    private const uint Magic = 0x4D435750; // 'PWCM'

    private MemoryMappedFile? _mmf;
    private MemoryMappedViewAccessor? _view;
    private byte* _ptr;
    private long _lastAttempt;

    public bool IsOpen => _ptr != null;

    private bool TryOpen()
    {
        long now = Environment.TickCount64;
        if (now - _lastAttempt < 1000) return false;
        _lastAttempt = now;
        try
        {
            _mmf = MemoryMappedFile.OpenExisting(MapName, MemoryMappedFileRights.ReadWrite);
            _view = _mmf.CreateViewAccessor(0, HeaderSize + FrameBytes, MemoryMappedFileAccess.ReadWrite);
            byte* p = null;
            _view.SafeMemoryMappedViewHandle.AcquirePointer(ref p);
            p += _view.PointerOffset;
            if (*(uint*)p != Magic || *(uint*)(p + 8) != Width || *(uint*)(p + 12) != Height)
            {
                _view.SafeMemoryMappedViewHandle.ReleasePointer();
                Close();
                return false;
            }
            _ptr = p;
            return true;
        }
        catch
        {
            Close();
            return false;
        }
    }

    public void Write(ReadOnlySpan<byte> nv12)
    {
        if (nv12.Length != FrameBytes) throw new ArgumentException("Tamano de frame invalido");
        if (_ptr == null && !TryOpen()) return;

        ref long seq = ref *(long*)(_ptr + 16);
        Interlocked.Increment(ref seq); // impar: escribiendo
        nv12.CopyTo(new Span<byte>(_ptr + HeaderSize, FrameBytes));
        Volatile.Write(ref *(long*)(_ptr + 24), Environment.TickCount64);
        Interlocked.Increment(ref seq); // par: listo
    }

    private void Close()
    {
        if (_ptr != null)
        {
            _view?.SafeMemoryMappedViewHandle.ReleasePointer();
            _ptr = null;
        }
        _view?.Dispose();
        _view = null;
        _mmf?.Dispose();
        _mmf = null;
    }

    public void Dispose() => Close();
}
