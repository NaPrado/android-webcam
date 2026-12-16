using System.Diagnostics;

namespace PhoneWebcam;

/// <summary>Helpers para conexion por USB usando "adb forward".</summary>
internal static class Adb
{
    public static string? Find(string? configured)
    {
        if (!string.IsNullOrWhiteSpace(configured) && File.Exists(configured)) return configured;

        var candidates = new List<string>
        {
            Path.Combine(AppContext.BaseDirectory, "adb.exe"),
            Path.Combine(AppContext.BaseDirectory, "platform-tools", "adb.exe"),
        };
        foreach (var env in new[] { "ANDROID_HOME", "ANDROID_SDK_ROOT" })
        {
            var v = Environment.GetEnvironmentVariable(env);
            if (!string.IsNullOrEmpty(v)) candidates.Add(Path.Combine(v, "platform-tools", "adb.exe"));
        }
        candidates.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "Android", "Sdk", "platform-tools", "adb.exe"));

        foreach (var dir in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(';', StringSplitOptions.RemoveEmptyEntries))
        {
            candidates.Add(Path.Combine(dir.Trim(), "adb.exe"));
        }

        return candidates.FirstOrDefault(File.Exists);
    }

    /// <summary>Ejecuta "adb forward tcp:port tcp:port". Devuelve null si OK o el mensaje de error.</summary>
    public static string? Forward(string adbPath, int port)
    {
        var err = ForwardCore(adbPath, $"forward tcp:{port} tcp:{port}");
        // Con varios dispositivos (p. ej. un emulador abierto) usar el conectado por USB.
        if (err == MultipleDevices) err = ForwardCore(adbPath, $"-d forward tcp:{port} tcp:{port}");
        return err;
    }

    private const string MultipleDevices = "Hay mas de un dispositivo conectado a adb.";

    private static string? ForwardCore(string adbPath, string args)
    {
        try
        {
            var psi = new ProcessStartInfo(adbPath, args)
            {
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
            };
            using var p = Process.Start(psi)!;
            string err = p.StandardError.ReadToEnd();
            p.StandardOutput.ReadToEnd();
            if (!p.WaitForExit(10000)) { try { p.Kill(); } catch { } return "adb no respondio."; }
            if (p.ExitCode != 0)
            {
                err = err.Trim();
                if (err.Contains("no devices", StringComparison.OrdinalIgnoreCase))
                    return "No hay ningun celular conectado por USB (o falta autorizar la depuracion USB).";
                if (err.Contains("more than one", StringComparison.OrdinalIgnoreCase))
                    return MultipleDevices;
                if (err.Contains("unauthorized", StringComparison.OrdinalIgnoreCase))
                    return "Autoriza la depuracion USB en el celular.";
                return string.IsNullOrEmpty(err) ? $"adb fallo (codigo {p.ExitCode})." : err;
            }
            return null;
        }
        catch (Exception ex)
        {
            return ex.Message;
        }
    }
}
