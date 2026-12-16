using System.Drawing;
using System.Drawing.Drawing2D;

namespace PhoneWebcam;

internal sealed class MainForm : Form
{
    private readonly Settings _settings = Settings.Load();
    private readonly FrameProcessor _processor = new();
    private readonly SharedFrameWriter _writer = new();
    private PhoneClient? _client;
    private H264Decoder? _decoder; // solo se usa en el hilo de recepcion
    private readonly byte[] _h264Nv12 = new byte[SharedFrameWriter.FrameBytes];
    private readonly byte[] _h264Preview = new byte[FrameProcessor.W / 2 * FrameProcessor.H / 2 * 4];

    // UI
    private readonly Label _vcamStatus = new() { AutoSize = true, MaximumSize = new Size(300, 0) };
    private readonly Button _installButton = new() { AutoSize = true };
    private readonly LinkLabel _uninstallLink = new() { Text = "Desinstalar camara virtual", AutoSize = true };
    private readonly RadioButton _wifiRadio = new() { Text = "WiFi", AutoSize = true };
    private readonly RadioButton _usbRadio = new() { Text = "USB (adb)", AutoSize = true };
    private readonly TextBox _hostBox = new() { Width = 150, PlaceholderText = "IP del celular" };
    private readonly NumericUpDown _portBox = new() { Minimum = 1, Maximum = 65535, Width = 70 };
    private readonly Button _connectButton = new() { Text = "Conectar", AutoSize = true, MinimumSize = new Size(120, 32) };
    private readonly Label _connStatus = new() { AutoSize = true, MaximumSize = new Size(300, 0), Text = "Desconectado" };
    private readonly CheckBox _mirrorBox = new() { Text = "Espejar horizontalmente", AutoSize = true };
    private readonly CheckBox _fillBox = new() { Text = "Recortar para llenar 16:9", AutoSize = true };
    private readonly ComboBox _rotationBox = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 80 };
    private readonly Label _stats = new() { AutoSize = true, ForeColor = SystemColors.GrayText };
    private readonly CheckBox _startupBox = new() { Text = "Iniciar con Windows (en segundo plano)", AutoSize = true };
    private readonly Label _bgHint = new()
    {
        Text = "Al cerrar esta ventana la app sigue en la bandeja del sistema (junto al reloj).",
        AutoSize = true,
        MaximumSize = new Size(300, 0),
        ForeColor = SystemColors.GrayText,
    };

    // Bandeja del sistema
    private readonly NotifyIcon _tray = new();
    private readonly ToolStripMenuItem _trayConnect = new("Conectar");
    private readonly ToolStripMenuItem _trayStartup = new("Iniciar con Windows") { CheckOnClick = true };
    private readonly Icon _iconIdle = AppIcon.Create(false);
    private readonly Icon _iconActive = AppIcon.Create(true);
    private bool _exiting;
    private bool _allowShow;
    private volatile bool _previewEnabled = true;
    private int _lastFps;
    private RegisteredWaitHandle? _showWait;
    private readonly PictureBox _preview = new()
    {
        Dock = DockStyle.Fill,
        SizeMode = PictureBoxSizeMode.Zoom,
        BackColor = Color.FromArgb(24, 24, 24),
    };

    private readonly System.Windows.Forms.Timer _timer = new() { Interval = 1000 };
    private int _framesThisSecond;
    private int _previewPending;
    private long _lastPreviewTick;
    private string? _lastError;

    public MainForm(bool startHidden, EventWaitHandle showEvent)
    {
        _allowShow = !startHidden;
        Text = "Phone Webcam";
        ClientSize = new Size(1040, 560);
        MinimumSize = new Size(800, 480);
        StartPosition = FormStartPosition.CenterScreen;
        Font = new Font("Segoe UI", 9.5f);
        Icon = _iconIdle;

        BuildLayout();
        LoadSettingsIntoUi();

        _installButton.Click += (_, _) => InstallOrUpdate();
        _uninstallLink.LinkClicked += (_, _) => Uninstall();
        _connectButton.Click += (_, _) => ToggleConnection();
        _wifiRadio.CheckedChanged += (_, _) => UpdateModeUi();
        _mirrorBox.CheckedChanged += (_, _) => _processor.Mirror = _mirrorBox.Checked;
        _fillBox.CheckedChanged += (_, _) => _processor.Fill = _fillBox.Checked;
        _rotationBox.SelectedIndexChanged += (_, _) => _processor.ExtraRotation = _rotationBox.SelectedIndex * 90;
        _timer.Tick += (_, _) => OnTick();
        _timer.Start();

        _startupBox.Checked = Startup.IsEnabled;
        _startupBox.CheckedChanged += (_, _) => SetStartup(_startupBox.Checked);
        BuildTray();
        FormClosing += OnFormClosing;
        Resize += (_, _) => { if (WindowState == FormWindowState.Minimized) HideToTray(); };
        VisibleChanged += (_, _) => _previewEnabled = Visible && WindowState != FormWindowState.Minimized;

        // Otra instancia pidio mostrar la ventana.
        _showWait = ThreadPool.RegisterWaitForSingleObject(showEvent,
            (_, _) => BeginInvokeSafe(ShowFromTray), null, Timeout.Infinite, executeOnlyOnce: false);

        InitVirtualCamera();
    }

    // ---------------- Segundo plano / bandeja ----------------

    private void BuildTray()
    {
        var menu = new ContextMenuStrip();
        var open = new ToolStripMenuItem("Abrir Phone Webcam", null, (_, _) => ShowFromTray())
        {
            Font = new Font(menu.Font, FontStyle.Bold),
        };
        _trayConnect.Click += (_, _) => ToggleConnection();
        _trayStartup.Checked = Startup.IsEnabled;
        _trayStartup.CheckedChanged += (_, _) => SetStartup(_trayStartup.Checked);
        menu.Items.Add(open);
        menu.Items.Add(_trayConnect);
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add(_trayStartup);
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add(new ToolStripMenuItem("Salir", null, (_, _) => ExitApp()));

        _tray.Icon = _iconIdle;
        _tray.Text = "Phone Webcam";
        _tray.ContextMenuStrip = menu;
        _tray.Visible = true;
        _tray.MouseClick += (_, e) => { if (e.Button == MouseButtons.Left) ShowFromTray(); };
    }

    // Permite arrancar oculto (--minimized) sin que la ventana parpadee.
    protected override void SetVisibleCore(bool value)
    {
        if (!_allowShow)
        {
            value = false;
            if (!IsHandleCreated) CreateHandle();
        }
        base.SetVisibleCore(value);
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        if (_settings.AutoConnect && _client == null)
        {
            BeginInvoke(() => { if (_client == null) ToggleConnection(); });
        }
    }

    private void ShowFromTray()
    {
        _allowShow = true;
        Show();
        if (WindowState == FormWindowState.Minimized) WindowState = FormWindowState.Normal;
        ShowInTaskbar = true;
        Activate();
        _previewEnabled = true;
    }

    private void HideToTray()
    {
        Hide();
        _previewEnabled = false;
        var old = _preview.Image;
        _preview.Image = null;
        old?.Dispose();
        if (!_settings.TrayHintShown)
        {
            _settings.TrayHintShown = true;
            _settings.Save();
            _tray.ShowBalloonTip(4000, "Phone Webcam sigue funcionando",
                "La camara virtual sigue activa. Abri la app o salí desde este icono.", ToolTipIcon.Info);
        }
    }

    private void OnFormClosing(object? sender, FormClosingEventArgs e)
    {
        if (!_exiting && e.CloseReason == CloseReason.UserClosing)
        {
            e.Cancel = true;
            HideToTray();
            return;
        }
        Shutdown();
    }

    private void ExitApp()
    {
        _exiting = true;
        Close();
    }

    private void SetStartup(bool enabled)
    {
        try { Startup.Set(enabled); }
        catch (Exception ex)
        {
            MessageBox.Show(this, "No se pudo cambiar el inicio automatico: " + ex.Message, Text,
                MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
        bool actual = Startup.IsEnabled;
        if (_startupBox.Checked != actual) _startupBox.Checked = actual;
        if (_trayStartup.Checked != actual) _trayStartup.Checked = actual;
    }

    private void BuildLayout()
    {
        var side = new FlowLayoutPanel
        {
            Dock = DockStyle.Left,
            Width = 330,
            FlowDirection = FlowDirection.TopDown,
            WrapContents = false,
            AutoScroll = true,
            Padding = new Padding(12),
        };

        var vcamGroup = Group("Camara virtual");
        vcamGroup.Controls.Add(_vcamStatus);
        vcamGroup.Controls.Add(_installButton);
        vcamGroup.Controls.Add(_uninstallLink);

        var connGroup = Group("Conexion con el celular");
        var modeRow = Row();
        modeRow.Controls.Add(_wifiRadio);
        modeRow.Controls.Add(_usbRadio);
        connGroup.Controls.Add(modeRow);
        var hostRow = Row();
        hostRow.Controls.Add(_hostBox);
        hostRow.Controls.Add(new Label { Text = ":", AutoSize = true, Margin = new Padding(0, 6, 0, 0) });
        hostRow.Controls.Add(_portBox);
        connGroup.Controls.Add(hostRow);
        connGroup.Controls.Add(_connectButton);
        connGroup.Controls.Add(_connStatus);

        var imgGroup = Group("Imagen");
        imgGroup.Controls.Add(_mirrorBox);
        imgGroup.Controls.Add(_fillBox);
        var rotRow = Row();
        rotRow.Controls.Add(new Label { Text = "Rotacion extra:", AutoSize = true, Margin = new Padding(0, 6, 6, 0) });
        _rotationBox.Items.AddRange(["0°", "90°", "180°", "270°"]);
        rotRow.Controls.Add(_rotationBox);
        imgGroup.Controls.Add(rotRow);

        side.Controls.Add(vcamGroup);
        side.Controls.Add(connGroup);
        side.Controls.Add(imgGroup);
        var genGroup = Group("Segundo plano");
        genGroup.Controls.Add(_startupBox);
        genGroup.Controls.Add(_bgHint);
        side.Controls.Add(genGroup);
        side.Controls.Add(_stats);

        Controls.Add(_preview);
        Controls.Add(side);
    }

    private static FlowLayoutPanel Group(string title)
    {
        var panel = new FlowLayoutPanel
        {
            FlowDirection = FlowDirection.TopDown,
            WrapContents = false,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Margin = new Padding(0, 0, 0, 14),
            MinimumSize = new Size(300, 0),
        };
        panel.Controls.Add(new Label
        {
            Text = title,
            AutoSize = true,
            Font = new Font("Segoe UI Semibold", 10.5f),
            Margin = new Padding(0, 0, 0, 6),
        });
        return panel;
    }

    private static FlowLayoutPanel Row() => new()
    {
        FlowDirection = FlowDirection.LeftToRight,
        WrapContents = false,
        AutoSize = true,
        Margin = new Padding(0, 0, 0, 6),
    };

    private void LoadSettingsIntoUi()
    {
        _hostBox.Text = _settings.Host;
        _portBox.Value = Math.Clamp(_settings.Port, 1, 65535);
        _usbRadio.Checked = _settings.UseUsb;
        _wifiRadio.Checked = !_settings.UseUsb;
        _mirrorBox.Checked = _settings.Mirror;
        _fillBox.Checked = _settings.Fill;
        _rotationBox.SelectedIndex = Math.Clamp(_settings.ExtraRotation / 90, 0, 3);
        _processor.Mirror = _settings.Mirror;
        _processor.Fill = _settings.Fill;
        _processor.ExtraRotation = _rotationBox.SelectedIndex * 90;
        UpdateModeUi();
    }

    private void SaveSettings()
    {
        _settings.Host = _hostBox.Text.Trim();
        _settings.Port = (int)_portBox.Value;
        _settings.UseUsb = _usbRadio.Checked;
        _settings.Mirror = _mirrorBox.Checked;
        _settings.Fill = _fillBox.Checked;
        _settings.ExtraRotation = _rotationBox.SelectedIndex * 90;
        _settings.Save();
    }

    private void UpdateModeUi()
    {
        bool connected = _client != null;
        _hostBox.Enabled = _wifiRadio.Checked && !connected;
        _portBox.Enabled = !connected;
        _wifiRadio.Enabled = _usbRadio.Enabled = !connected;
        _connectButton.Text = connected ? "Desconectar" : "Conectar";
        _trayConnect.Text = connected ? "Desconectar" : "Conectar";
        UpdateTray();
    }

    private void UpdateTray()
    {
        bool connected = _client != null;
        bool streaming = connected && _lastFps > 0;
        var icon = streaming ? _iconActive : _iconIdle;
        if (_tray.Icon != icon) { _tray.Icon = icon; Icon = icon; }
        string text = !connected ? "Phone Webcam - desconectado"
            : streaming ? $"Phone Webcam - transmitiendo ({_lastFps} fps)"
            : "Phone Webcam - " + _connStatus.Text;
        _tray.Text = text.Length > 63 ? text[..63] : text;
    }

    // ---------------- Camara virtual ----------------

    private void InitVirtualCamera()
    {
        if (!File.Exists(VirtualCamera.BundledDllPath))
        {
            SetVcamStatus($"Falta {VirtualCamera.DllName} junto al ejecutable.", error: true);
            _installButton.Visible = false;
            _uninstallLink.Visible = false;
            return;
        }
        if (!VirtualCamera.IsOsSupported())
        {
            SetVcamStatus("Este Windows no soporta camaras virtuales (se requiere Windows 11).", error: true);
            _installButton.Visible = false;
            _uninstallLink.Visible = false;
            return;
        }

        var state = VirtualCamera.GetInstallState();
        _uninstallLink.Visible = state != VirtualCamera.InstallState.NotInstalled;
        switch (state)
        {
            case VirtualCamera.InstallState.NotInstalled:
                SetVcamStatus("No instalada. Hace falta instalarla una vez (requiere permisos de administrador).", error: true);
                _installButton.Text = "Instalar camara virtual";
                _installButton.Visible = true;
                return;
            case VirtualCamera.InstallState.Outdated:
                _installButton.Text = "Actualizar camara virtual";
                _installButton.Visible = true;
                break;
            default:
                _installButton.Visible = false;
                break;
        }

        int hr = VirtualCamera.Start();
        if (hr < 0)
        {
            SetVcamStatus($"No se pudo crear la camara virtual (0x{hr:X8}).", error: true);
            _installButton.Text = "Reinstalar camara virtual";
            _installButton.Visible = true;
        }
        else
        {
            SetVcamStatus($"Activa: elegi \"{VirtualCamera.FriendlyName}\" en Zoom, Teams, Meet, OBS, etc." +
                          (state == VirtualCamera.InstallState.Outdated ? " (hay una version nueva para instalar)" : ""), error: false);
        }
    }

    private void SetVcamStatus(string text, bool error)
    {
        _vcamStatus.Text = text;
        _vcamStatus.ForeColor = error ? Color.Firebrick : Color.SeaGreen;
    }

    private void InstallOrUpdate()
    {
        VirtualCamera.Stop();
        UseWaitCursor = true;
        bool ok = VirtualCamera.RunElevated("--install", out var error);
        UseWaitCursor = false;
        if (!ok) MessageBox.Show(this, "No se pudo instalar la camara virtual.\n\n" + error, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
        InitVirtualCamera();
    }

    private void Uninstall()
    {
        if (MessageBox.Show(this, "¿Desinstalar la camara virtual \"Phone Webcam\"?", Text,
                MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
        VirtualCamera.Stop();
        if (!VirtualCamera.RunElevated("--uninstall", out var error))
            MessageBox.Show(this, "No se pudo desinstalar.\n\n" + error, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
        InitVirtualCamera();
    }

    // ---------------- Conexion ----------------

    private void ToggleConnection()
    {
        if (_client != null)
        {
            Disconnect();
            return;
        }

        bool usb = _usbRadio.Checked;
        string host = _hostBox.Text.Trim();
        if (!usb && string.IsNullOrWhiteSpace(host))
        {
            MessageBox.Show(this, "Ingresa la IP que muestra la app en el celular.", Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }

        string? adb = null;
        if (usb)
        {
            adb = Adb.Find(_settings.AdbPath);
            if (adb == null)
            {
                using var dlg = new OpenFileDialog
                {
                    Title = "No se encontro adb.exe - seleccionalo (Android platform-tools)",
                    Filter = "adb.exe|adb.exe",
                };
                if (dlg.ShowDialog(this) != DialogResult.OK) return;
                adb = dlg.FileName;
                _settings.AdbPath = adb;
            }
        }

        _settings.AutoConnect = true;
        SaveSettings();
        _client = new PhoneClient { UseUsb = usb, Host = host, Port = (int)_portBox.Value, AdbPath = adb };
        _client.StatusChanged += s => BeginInvokeSafe(() => _connStatus.Text = s);
        _client.FrameReceived += OnFrame;
        _client.Connected += ResetDecoder;
        _client.Start();
        UpdateModeUi();
    }

    private void Disconnect()
    {
        _settings.AutoConnect = false;
        _settings.Save();
        var c = _client;
        _client = null;
        c?.Stop();
        ResetDecoder();
        _connStatus.Text = "Desconectado";
        var old = _preview.Image;
        _preview.Image = null;
        old?.Dispose();
        UpdateModeUi();
    }

    // Se ejecuta en el hilo de recepcion: cada conexion nueva empieza con un decodificador limpio.
    private void ResetDecoder()
    {
        _decoder?.Dispose();
        _decoder = null;
    }

    // Se ejecuta en el hilo de recepcion.
    private void OnFrame(byte[] data, int length, int rotation, int flags)
    {
        Bitmap? canvas = null;
        // La vista previa se actualiza a ~15 fps como maximo (dibujarla cuesta CPU).
        long now = Environment.TickCount64;
        bool wantPreview = _previewEnabled && Volatile.Read(ref _previewPending) == 0 && now - _lastPreviewTick >= 66;
        if (wantPreview) _lastPreviewTick = now;
        try
        {
            if ((flags & PhoneClient.FlagH264) != 0)
            {
                // Todo en C++: decodificar + rotar/espejar/escalar directo a NV12.
                _decoder ??= new H264Decoder();
                int rot = rotation + _processor.ExtraRotation;
                if (!_decoder.Decode(data, length, rot, _processor.Mirror, _processor.Fill,
                        _h264Nv12, FrameProcessor.W, FrameProcessor.H, wantPreview ? _h264Preview : null,
                        out int sw, out int sh))
                {
                    return; // el decodificador todavia no entrego imagen
                }
                _processor.SourceWidth = sw;
                _processor.SourceHeight = sh;
                _writer.Write(_h264Nv12);
            }
            else
            {
                canvas = _processor.ProcessJpeg(data, length, rotation);
                _writer.Write(_processor.Nv12);
            }
            _lastError = null;
        }
        catch (Exception ex)
        {
            _lastError = "Error procesando frame: " + ex.Message;
            return;
        }
        Interlocked.Increment(ref _framesThisSecond);

        if (!wantPreview) return;
        if (Interlocked.CompareExchange(ref _previewPending, 1, 0) != 0) return;
        Bitmap small;
        try
        {
            small = new Bitmap(640, 360, System.Drawing.Imaging.PixelFormat.Format32bppRgb);
            if (canvas != null)
            {
                using var g = Graphics.FromImage(small);
                g.InterpolationMode = InterpolationMode.Bilinear;
                g.DrawImage(canvas, 0, 0, 640, 360);
            }
            else
            {
                var bits = small.LockBits(new Rectangle(0, 0, 640, 360),
                    System.Drawing.Imaging.ImageLockMode.WriteOnly, System.Drawing.Imaging.PixelFormat.Format32bppRgb);
                for (int y = 0; y < 360; y++)
                    System.Runtime.InteropServices.Marshal.Copy(_h264Preview, y * 640 * 4, bits.Scan0 + y * bits.Stride, 640 * 4);
                small.UnlockBits(bits);
            }
        }
        catch
        {
            _previewPending = 0;
            return;
        }
        if (!BeginInvokeSafe(() =>
            {
                if (_client != null)
                {
                    var old = _preview.Image;
                    _preview.Image = small;
                    old?.Dispose();
                }
                else
                {
                    small.Dispose();
                }
                _previewPending = 0;
            }))
        {
            small.Dispose();
            _previewPending = 0;
        }
    }

    private void OnTick()
    {
        int fps = Interlocked.Exchange(ref _framesThisSecond, 0);
        _lastFps = fps;
        UpdateTray();
        if (_client == null)
        {
            _stats.Text = "";
            return;
        }
        var parts = new List<string> { $"{fps} fps" };
        if (_processor.SourceWidth > 0) parts.Add($"origen {_processor.SourceWidth}x{_processor.SourceHeight}");
        parts.Add($"salida {FrameProcessor.W}x{FrameProcessor.H}");
        parts.Add(_writer.IsOpen ? "enviando a la camara virtual" : "esperando que una app abra la camara");
        _stats.Text = string.Join(" · ", parts) + (_lastError != null ? "\n" + _lastError : "");
    }

    private bool BeginInvokeSafe(Action a)
    {
        if (IsDisposed || !IsHandleCreated) return false;
        try { BeginInvoke(a); return true; } catch { return false; }
    }

    private void Shutdown()
    {
        _settings.AutoConnect = _client != null;
        SaveSettings();
        _showWait?.Unregister(null);
        _tray.Visible = false;
        _tray.Dispose();
        _timer.Stop();
        _client?.Stop();
        _client = null;
        ResetDecoder();
        VirtualCamera.Stop();
        _writer.Dispose();
        _processor.Dispose();
    }
}
