using System.Buffers.Binary;
using System.Net.Sockets;

namespace PhoneWebcam;

/// <summary>
/// Se conecta al servidor del celular y recibe frames.
/// Protocolo (big-endian), por frame:
///   "PWC1" | uint32 largo | uint16 rotacion (grados) | uint8 flags | uint8 reservado | datos
/// flags: bit0 = camara frontal, bit1 = H.264 Annex-B (si no, JPEG), bit2 = keyframe
/// </summary>
internal sealed class PhoneClient
{
    public const int DefaultPort = 4747;
    private const int HeaderSize = 12;
    private const int MaxFrame = 16 * 1024 * 1024;

    public const int FlagFront = 1, FlagH264 = 2, FlagKeyFrame = 4;

    public delegate void FrameHandler(byte[] data, int length, int rotation, int flags);

    public event FrameHandler? FrameReceived;
    /// <summary>Se dispara (en el hilo de recepcion) al iniciar cada conexion nueva.</summary>
    public event Action? Connected;
    public event Action<string>? StatusChanged;

    private CancellationTokenSource? _cts;
    private Thread? _thread;

    public bool UseUsb { get; init; }
    public string Host { get; init; } = "";
    public int Port { get; init; } = DefaultPort;
    public string? AdbPath { get; init; }

    public void Start()
    {
        _cts = new CancellationTokenSource();
        var token = _cts.Token;
        _thread = new Thread(() => Run(token)) { IsBackground = true, Name = "PhoneClient" };
        _thread.Start();
    }

    public void Stop()
    {
        _cts?.Cancel();
        _thread?.Join(3000);
        _thread = null;
    }

    private TcpClient? _client;

    private void Run(CancellationToken ct)
    {
        using var reg = ct.Register(() => { try { _client?.Close(); } catch { } });
        byte[] header = new byte[HeaderSize];
        byte[] buffer = new byte[512 * 1024];

        while (!ct.IsCancellationRequested)
        {
            string host = Host;
            try
            {
                if (UseUsb)
                {
                    if (AdbPath == null)
                    {
                        StatusChanged?.Invoke("No se encontro adb.exe (Android platform-tools).");
                        Wait(ct, 3000);
                        continue;
                    }
                    var err = Adb.Forward(AdbPath, Port);
                    if (err != null)
                    {
                        StatusChanged?.Invoke("USB: " + err);
                        Wait(ct, 2000);
                        continue;
                    }
                    host = "127.0.0.1";
                }

                StatusChanged?.Invoke($"Conectando a {host}:{Port}...");
                _client = new TcpClient { NoDelay = true, ReceiveBufferSize = 1 << 20 };
                var connectTask = _client.ConnectAsync(host, Port, ct).AsTask();
                if (!connectTask.Wait(4000, ct)) throw new TimeoutException("Tiempo de conexion agotado");

                _client.ReceiveTimeout = 5000;
                using var stream = _client.GetStream();
                bool announced = false;
                Connected?.Invoke();

                while (!ct.IsCancellationRequested)
                {
                    stream.ReadExactly(header, 0, HeaderSize);
                    if (header[0] != 'P' || header[1] != 'W' || header[2] != 'C' || header[3] != '1')
                        throw new InvalidDataException("Protocolo invalido (¿version de la app de Android distinta?)");

                    int len = (int)BinaryPrimitives.ReadUInt32BigEndian(header.AsSpan(4));
                    int rotation = BinaryPrimitives.ReadUInt16BigEndian(header.AsSpan(8));
                    int flags = header[10];
                    if (len <= 0 || len > MaxFrame) throw new InvalidDataException("Tamano de frame invalido");
                    if (buffer.Length < len) buffer = new byte[Math.Max(len, buffer.Length * 2)];
                    stream.ReadExactly(buffer, 0, len);

                    if (!announced)
                    {
                        StatusChanged?.Invoke($"Conectado a {(UseUsb ? "USB" : host)}" +
                            ((flags & FlagH264) != 0 ? " (H.264)" : " (JPEG)"));
                        announced = true;
                    }
                    FrameReceived?.Invoke(buffer, len, rotation, flags);
                }
            }
            catch (Exception ex) when (!ct.IsCancellationRequested)
            {
                var msg = ex is AggregateException ae ? ae.InnerException?.Message ?? ex.Message : ex.Message;
                StatusChanged?.Invoke($"Desconectado: {msg}. Reintentando...");
                Wait(ct, 1500);
            }
            catch
            {
                // cancelado
            }
            finally
            {
                try { _client?.Close(); } catch { }
                _client = null;
            }
        }
        StatusChanged?.Invoke("Desconectado");
    }

    private static void Wait(CancellationToken ct, int ms)
    {
        try { Task.Delay(ms, ct).Wait(ct); } catch { }
    }
}
