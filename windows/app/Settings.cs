using System.Text.Json;

namespace PhoneWebcam;

internal sealed class Settings
{
    public string Host { get; set; } = "192.168.0.";
    public int Port { get; set; } = PhoneClient.DefaultPort;
    public bool UseUsb { get; set; }
    public bool Mirror { get; set; }
    public bool Fill { get; set; } = true;
    public int ExtraRotation { get; set; }
    public string? AdbPath { get; set; }

    private static string FilePath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "PhoneWebcam", "settings.json");

    public static Settings Load()
    {
        try
        {
            if (File.Exists(FilePath))
                return JsonSerializer.Deserialize<Settings>(File.ReadAllText(FilePath)) ?? new Settings();
        }
        catch { }
        return new Settings();
    }

    public void Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(FilePath)!);
            File.WriteAllText(FilePath, JsonSerializer.Serialize(this, new JsonSerializerOptions { WriteIndented = true }));
        }
        catch { }
    }
}
