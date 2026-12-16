using System.Diagnostics;
using System.Runtime.InteropServices;
using Microsoft.Win32;

namespace PhoneWebcam;

/// <summary>
/// Registro (instalacion) de la fuente de camara virtual y creacion/eliminacion
/// de la camara via MFCreateVirtualCamera (Windows 11).
/// </summary>
internal static class VirtualCamera
{
    public const string DllName = "PhoneWebcamSource.dll";
    public const string Clsid = "{7B3F1C2A-5D4E-4F8A-9B6C-2E1D0A9F8C31}";
    public const string FriendlyName = "Phone Webcam";

    public static string InstallDir =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "PhoneWebcam");

    public static string InstalledDllPath => Path.Combine(InstallDir, DllName);
    public static string BundledDllPath => Path.Combine(AppContext.BaseDirectory, DllName);

    [DllImport(DllName, ExactSpelling = true)]
    private static extern int PwcIsSupported();

    [DllImport(DllName, ExactSpelling = true, CharSet = CharSet.Unicode)]
    private static extern int PwcStartVirtualCamera(string friendlyName);

    [DllImport(DllName, ExactSpelling = true)]
    private static extern int PwcStopVirtualCamera();

    public static bool IsActive { get; private set; }

    public enum InstallState { NotInstalled, Installed, Outdated }

    public static InstallState GetInstallState()
    {
        using var key = Registry.LocalMachine.OpenSubKey($@"SOFTWARE\Classes\CLSID\{Clsid}\InprocServer32");
        var path = key?.GetValue(null) as string;
        if (string.IsNullOrEmpty(path) || !File.Exists(path)) return InstallState.NotInstalled;
        try
        {
            if (File.Exists(BundledDllPath) && !FilesEqual(path, BundledDllPath)) return InstallState.Outdated;
        }
        catch { /* si no se puede comparar, asumimos instalado */ }
        return InstallState.Installed;
    }

    private static bool FilesEqual(string a, string b)
    {
        var fa = new FileInfo(a);
        var fb = new FileInfo(b);
        if (fa.Length != fb.Length) return false;
        return File.ReadAllBytes(a).AsSpan().SequenceEqual(File.ReadAllBytes(b));
    }

    public static bool IsOsSupported()
    {
        try { return PwcIsSupported() == 0; }
        catch { return false; }
    }

    /// <summary>Crea la camara virtual (vive mientras la app este abierta).</summary>
    public static int Start()
    {
        if (IsActive) return 0;
        int hr = PwcStartVirtualCamera(FriendlyName);
        IsActive = hr >= 0;
        return hr;
    }

    public static void Stop()
    {
        if (!IsActive) return;
        try { PwcStopVirtualCamera(); } catch { }
        IsActive = false;
    }

    /// <summary>Relanza esta app como administrador con el argumento dado y espera.</summary>
    public static bool RunElevated(string arg, out string error)
    {
        error = "";
        try
        {
            var psi = new ProcessStartInfo(Environment.ProcessPath!, arg)
            {
                UseShellExecute = true,
                Verb = "runas",
            };
            using var p = Process.Start(psi)!;
            p.WaitForExit();
            if (p.ExitCode != 0)
            {
                error = $"El instalador termino con codigo 0x{p.ExitCode:X8}.";
                return false;
            }
            return true;
        }
        catch (System.ComponentModel.Win32Exception ex) when (ex.NativeErrorCode == 1223)
        {
            error = "Se cancelo la elevacion de permisos.";
            return false;
        }
        catch (Exception ex)
        {
            error = ex.Message;
            return false;
        }
    }

    // ---------- Ejecutado en el proceso elevado ----------

    public static int InstallElevated()
    {
        try
        {
            Directory.CreateDirectory(InstallDir);
            foreach (var old in Directory.GetFiles(InstallDir, "*.old"))
            {
                try { File.Delete(old); } catch { }
            }

            var target = InstalledDllPath;
            if (File.Exists(target))
            {
                try
                {
                    File.Copy(BundledDllPath, target, overwrite: true);
                }
                catch (IOException)
                {
                    // La DLL esta cargada por el Frame Server: se puede renombrar pero no sobrescribir.
                    File.Move(target, target + "." + DateTime.Now.Ticks + ".old");
                    File.Copy(BundledDllPath, target);
                }
            }
            else
            {
                File.Copy(BundledDllPath, target);
            }

            return CallExport(target, "DllRegisterServer");
        }
        catch (Exception ex)
        {
            return ex.HResult != 0 ? ex.HResult : -1;
        }
    }

    public static int UninstallElevated()
    {
        try
        {
            int hr = 0;
            if (File.Exists(InstalledDllPath)) hr = CallExport(InstalledDllPath, "DllUnregisterServer");
            else Registry.LocalMachine.DeleteSubKeyTree($@"SOFTWARE\Classes\CLSID\{Clsid}", throwOnMissingSubKey: false);

            foreach (var f in Directory.Exists(InstallDir) ? Directory.GetFiles(InstallDir) : [])
            {
                try { File.Delete(f); }
                catch
                {
                    try { File.Move(f, f + "." + DateTime.Now.Ticks + ".old"); } catch { }
                }
            }
            return hr;
        }
        catch (Exception ex)
        {
            return ex.HResult != 0 ? ex.HResult : -1;
        }
    }

    private static unsafe int CallExport(string dllPath, string export)
    {
        var lib = NativeLibrary.Load(dllPath);
        try
        {
            var fn = (delegate* unmanaged[Stdcall]<int>)NativeLibrary.GetExport(lib, export);
            return fn();
        }
        finally
        {
            NativeLibrary.Free(lib);
        }
    }
}
