namespace PhoneWebcam;

internal static class Program
{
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

        using var mutex = new Mutex(true, @"Local\PhoneWebcamApp", out bool first);
        if (!first)
        {
            MessageBox.Show("Phone Webcam ya esta abierta.", "Phone Webcam", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return 0;
        }

        ApplicationConfiguration.Initialize();
        Application.Run(new MainForm());
        return 0;
    }
}
