#include "FrameReader.h"
#include <sddl.h>
#include <cstring>

static const UINT32 kMappingSize = VCAM_HEADER_SIZE + VCAM_FRAME_BYTES;
static const ULONGLONG kStaleMs = 2500;

FrameReader::FrameReader()
{
    _placeholder = new (std::nothrow) BYTE[VCAM_FRAME_BYTES];
    _lastGood = new (std::nothrow) BYTE[VCAM_FRAME_BYTES];
    BuildPlaceholder();
    TryOpen();
}

FrameReader::~FrameReader()
{
    Close();
    delete[] _placeholder;
    delete[] _lastGood;
}

void FrameReader::Close()
{
    if (_view) { UnmapViewOfFile(_view); _view = nullptr; }
    if (_mapping) { CloseHandle(_mapping); _mapping = nullptr; }
}

void FrameReader::TryOpen()
{
    if (_view) return;
    _lastOpenAttempt = GetTickCount64();

    // Acceso para SYSTEM, LocalService, administradores y usuarios interactivos/autenticados.
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, FALSE };
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;NS)(A;;GA;;;BA)(A;;GA;;;IU)(A;;GA;;;AU)",
            SDDL_REVISION_1, &sd, nullptr))
    {
        sa.lpSecurityDescriptor = sd;
    }

    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, sd ? &sa : nullptr, PAGE_READWRITE, 0, kMappingSize, VCAM_SHARED_NAME);
    bool created = h && GetLastError() != ERROR_ALREADY_EXISTS;
    if (!h)
    {
        // Sin privilegio para crear en Global: intentar abrir una existente.
        h = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, VCAM_SHARED_NAME);
    }
    if (sd) LocalFree(sd);
    if (!h) return;

    BYTE* view = static_cast<BYTE*>(MapViewOfFile(h, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, kMappingSize));
    if (!view) { CloseHandle(h); return; }

    auto* hdr = reinterpret_cast<SharedHeader*>(view);
    if (created || hdr->magic != VCAM_MAGIC)
    {
        hdr->version = 1;
        hdr->width = VCAM_WIDTH;
        hdr->height = VCAM_HEIGHT;
        hdr->seq = 0;
        hdr->tick = 0;
        MemoryBarrier();
        hdr->magic = VCAM_MAGIC;
    }
    _mapping = h;
    _view = view;
}

void FrameReader::BuildPlaceholder()
{
    if (!_placeholder) return;
    // Barras de color atenuadas (BT.709, rango limitado) como indicador de "sin senal".
    struct Yuv { BYTE y, u, v; };
    static const Yuv bars[] = {
        { 120, 128, 128 }, // gris
        { 113,  44, 136 }, // amarillo
        {  95, 147,  44 }, // cian
        {  88,  63,  52 }, // verde
        {  50, 193, 204 }, // magenta
        {  43, 109, 212 }, // rojo
        {  25, 212, 120 }, // azul
        {  20, 128, 128 }, // negro
    };
    const UINT32 n = ARRAYSIZE(bars);
    BYTE* y = _placeholder;
    BYTE* uv = _placeholder + VCAM_WIDTH * VCAM_HEIGHT;
    for (UINT32 row = 0; row < VCAM_HEIGHT; row++)
    {
        for (UINT32 col = 0; col < VCAM_WIDTH; col++)
        {
            y[row * VCAM_WIDTH + col] = bars[col * n / VCAM_WIDTH].y;
        }
    }
    for (UINT32 row = 0; row < VCAM_HEIGHT / 2; row++)
    {
        for (UINT32 col = 0; col < VCAM_WIDTH; col += 2)
        {
            const Yuv& b = bars[col * n / VCAM_WIDTH];
            uv[row * VCAM_WIDTH + col] = b.u;
            uv[row * VCAM_WIDTH + col + 1] = b.v;
        }
    }
}

void FrameReader::ReadFrame(BYTE* dst)
{
    if (!_view && GetTickCount64() - _lastOpenAttempt > 1000)
    {
        TryOpen();
    }

    if (_view)
    {
        auto* hdr = reinterpret_cast<SharedHeader*>(_view);
        const BYTE* src = _view + VCAM_HEADER_SIZE;
        LONG64 tick = hdr->tick;
        bool fresh = hdr->magic == VCAM_MAGIC && tick != 0 && GetTickCount64() - (ULONGLONG)tick < kStaleMs;
        if (fresh)
        {
            for (int attempt = 0; attempt < 4; attempt++)
            {
                LONG64 s1 = InterlockedCompareExchange64(&hdr->seq, 0, 0);
                if (s1 & 1) { YieldProcessor(); Sleep(0); continue; }
                memcpy(dst, src, VCAM_FRAME_BYTES);
                MemoryBarrier();
                LONG64 s2 = InterlockedCompareExchange64(&hdr->seq, 0, 0);
                if (s1 == s2)
                {
                    if (_lastGood) { memcpy(_lastGood, dst, VCAM_FRAME_BYTES); _hasLastGood = true; }
                    return;
                }
            }
            // No se logro una copia consistente: usar el ultimo frame bueno.
            if (_hasLastGood) { memcpy(dst, _lastGood, VCAM_FRAME_BYTES); return; }
            return; // usar la copia (posiblemente con algo de tearing)
        }
    }

    if (_placeholder) memcpy(dst, _placeholder, VCAM_FRAME_BYTES);
    else memset(dst, 16, VCAM_FRAME_BYTES);
}
