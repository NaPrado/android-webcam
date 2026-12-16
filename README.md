# Phone Webcam

Usá tu celular Android como webcam en Windows 11. La cámara aparece como **"Phone Webcam"** en
Zoom, Teams, Google Meet, Discord, OBS, la app Cámara de Windows, etc.

```
Celular (Android)                          PC (Windows 11)
┌──────────────────┐  TCP 4747 (H.264)   ┌─────────────────────┐  memoria   ┌──────────────────────┐
│ Cámara → encoder │ ──── WiFi / USB ──▶ │ PhoneWebcam.exe     │ ─────────▶ │ Camara virtual (DLL) │──▶ Zoom/Teams/...
│ H.264 por HW     │                     │ decodifica → NV12   │ compartida │ Media Foundation     │
└──────────────────┘                     └─────────────────────┘            └──────────────────────┘
```

## Uso

1. **Android:** instalá `dist/PhoneWebcam.apk`, abrila y aceptá el permiso de cámara.
   Arriba muestra la IP (por ejemplo `192.168.0.23:4747`).
2. **Windows:** abrí `dist/PhoneWebcam-Windows/PhoneWebcam.exe`.
   - La primera vez tocá **"Instalar cámara virtual"** (pide permisos de administrador una sola vez:
     copia la DLL a `C:\Program Files\PhoneWebcam` y la registra).
   - Elegí **WiFi** (escribí la IP del celular) o **USB (adb)** y tocá **Conectar**.
3. En Zoom/Teams/Meet elegí la cámara **"Phone Webcam"**.

Probada en **Discord** y **WhatsApp Web**.

La cámara virtual existe mientras `PhoneWebcam.exe` está abierto. Si el celular se desconecta, la
cámara muestra barras de color y la app reintenta conectarse sola.

### Segundo plano

Al cerrar o minimizar la ventana, la app queda en la **bandeja del sistema** (junto al reloj) y la
cámara sigue activa. Desde el ícono podés abrirla, conectar/desconectar, activar **"Iniciar con
Windows"** o salir. Si la cerraste estando conectada, la próxima vez se reconecta sola.

### Conexión por USB

Necesita la **depuración USB** activada en el celular (Opciones de desarrollador) y `adb.exe`
(Android platform-tools). La app lo busca en el PATH, `ANDROID_HOME` y `%LOCALAPPDATA%\Android\Sdk`;
si no lo encuentra te pide que lo selecciones. USB suele dar menos latencia y más estabilidad que WiFi.

### Opciones

- **Celular:** cambiar cámara frontal/trasera, resolución (480p/720p/1080p), FPS (15/24/30), códec
  (H.264 o JPEG), linterna y "Apagar pantalla" (pantalla en negro para ahorrar batería).
  Si Android avisa que el celular está caliente, baja solo a 15 fps.
  Girá el celular a horizontal para obtener imagen 16:9 sin recorte.
- **PC:** espejar, recortar para llenar 16:9 (o agregar bandas negras) y rotación extra.

### Calor y consumo

Por defecto el celular usa **H.264**: la cámara escribe directo en el encoder de video por hardware,
sin pasar por el CPU. Mientras la PC está conectada, el celular no muestra vista previa (se ve en la
PC). Medido en un Poco X3 Pro a 1080p, la app usa ~21 % de CPU con H.264 contra ~46 % con JPEG, y
encima transmite más fps. **JPEG** queda como alternativa por si el encoder de algún celular falla.

Para que caliente lo menos posible: **720p**, **15–24 fps** y "Apagar pantalla". La cámara virtual
sale en 1280x720, así que 1080p no mejora la imagen final y cuesta más en ambos lados.

## Requisitos

- Windows 11 (la API `MFCreateVirtualCamera` no existe en Windows 10) y .NET 10 Desktop Runtime.
- Android 7.0+ (API 24).

## Compilar

Requiere Visual Studio 2022 Build Tools (C++), CMake, .NET 10 SDK, JDK 17+ y Android SDK.

```powershell
.\build.ps1            # todo
.\build.ps1 -SkipAndroid
```

## Estructura

| Carpeta | Contenido |
|---|---|
| `android/` | App Android (Kotlin, CameraX): captura, codifica a JPEG y sirve por TCP en el puerto 4747 |
| `windows/vcam/` | DLLs C++: la fuente de cámara virtual de Media Foundation (corre dentro del servicio *Windows Camera Frame Server*) y el decodificador H.264 (MFT de Windows + rotado/escalado directo a NV12) |
| `windows/app/` | App WinForms (C#): recibe frames, los rota/escala a 1280x720 NV12 y los publica en memoria compartida (`Global\PhoneWebcamFrames`) |

### Protocolo

Por cada frame (big-endian): `"PWC1"` · `uint32` largo · `uint16` rotación en grados · `uint8` flags
(bit 0 = cámara frontal, bit 1 = H.264 Annex-B / si no JPEG, bit 2 = keyframe) · `uint8` reservado · datos.
En H.264 cada keyframe incluye SPS/PPS.

## Desinstalar

En la app de Windows: link **"Desinstalar cámara virtual"**.
