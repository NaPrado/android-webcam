namespace PhoneWebcam;

internal static class Program
{
    public const string ShowEventName = @"Local\PhoneWebcamApp.Show";

    [STAThread]
    private static int Main(string[] args)
    {
        // Modos elevados (los lanza la propia app con "runas").
        if (args.Length > 0)
        {
            switch (args[0])
            {
                case "--install": return VirtualCamera.InstallElevated();
                case "--uninstall": return VirtualCamera.UninstallElevated();
            }
        }

        bool startHidden = args.Contains("--minimized", StringComparer.OrdinalIgnoreCase);

        using var mutex = new Mutex(true, @"Local\PhoneWebcamApp", out bool first);
        if (!first)
        {
            // Ya hay una instancia (quizas en la bandeja): pedirle que se muestre.
            try
            {
                using var ev = EventWaitHandle.OpenExisting(ShowEventName);
                ev.Set();
            }
            catch { }
            return 0;
        }

        using var showEvent = new EventWaitHandle(false, EventResetMode.AutoReset, ShowEventName);

        ApplicationConfiguration.Initialize();
        Application.Run(new MainForm(startHidden, showEvent));
        return 0;
    }
}
