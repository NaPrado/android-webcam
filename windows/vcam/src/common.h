#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfvirtualcamera.h>
#include <ks.h>
#include <ksproxy.h>
#include <ksmedia.h>
#include <wrl/client.h>
#include <new>

using Microsoft::WRL::ComPtr;

// CLSID de la fuente de la camara virtual.
// {7B3F1C2A-5D4E-4F8A-9B6C-2E1D0A9F8C31}
inline constexpr GUID CLSID_PhoneWebcamSource =
    { 0x7b3f1c2a, 0x5d4e, 0x4f8a, { 0x9b, 0x6c, 0x2e, 0x1d, 0x0a, 0x9f, 0x8c, 0x31 } };

// Formato de salida fijo de la camara virtual.
inline constexpr UINT32 VCAM_WIDTH = 1280;
inline constexpr UINT32 VCAM_HEIGHT = 720;
inline constexpr UINT32 VCAM_FPS = 30;
inline constexpr UINT32 VCAM_FRAME_BYTES = VCAM_WIDTH * VCAM_HEIGHT * 3 / 2; // NV12

// Memoria compartida entre la app de Windows (escritor) y la fuente (lector).
// La crea la fuente (que corre dentro del servicio Frame Server) en el espacio Global.
#define VCAM_SHARED_NAME L"Global\\PhoneWebcamFrames"
inline constexpr UINT32 VCAM_MAGIC = 0x4D435750; // 'PWCM'
inline constexpr UINT32 VCAM_HEADER_SIZE = 64;

#pragma pack(push, 1)
struct SharedHeader
{
    UINT32 magic;          // 0
    UINT32 version;        // 4
    UINT32 width;          // 8
    UINT32 height;         // 12
    volatile LONG64 seq;   // 16  seqlock: impar mientras se escribe
    volatile LONG64 tick;  // 24  GetTickCount64() de la ultima escritura
    BYTE reserved[32];     // 32..63
};
#pragma pack(pop)
static_assert(sizeof(SharedHeader) == VCAM_HEADER_SIZE, "header size");

extern HMODULE g_hModule;
extern volatile LONG g_objectCount;

inline void DllAddRef() { InterlockedIncrement(&g_objectCount); }
inline void DllRelease() { InterlockedDecrement(&g_objectCount); }

// Bloqueo RAII simple
class SrwGuard
{
public:
    explicit SrwGuard(SRWLOCK& l) : _l(l) { AcquireSRWLockExclusive(&_l); }
    ~SrwGuard() { ReleaseSRWLockExclusive(&_l); }
    SrwGuard(const SrwGuard&) = delete;
    SrwGuard& operator=(const SrwGuard&) = delete;
private:
    SRWLOCK& _l;
};

#define RETURN_IF_FAILED(expr) do { HRESULT _hr = (expr); if (FAILED(_hr)) return _hr; } while (0)
