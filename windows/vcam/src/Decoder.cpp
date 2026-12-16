// Decodificador H.264 (Annex-B) -> BGRA usando el MFT de Media Foundation.
// Se compila como PhoneWebcamDecoder.dll y lo usa la app de Windows.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include <codecapi.h>
#include <wrl/client.h>
#include <new>
#include <cstring>
#include <cmath>
#include <algorithm>

using Microsoft::WRL::ComPtr;

#define RETURN_IF_FAILED(expr) do { HRESULT _hr = (expr); if (FAILED(_hr)) return _hr; } while (0)

namespace
{
    struct Decoder
    {
        ComPtr<IMFTransform> mft;
        UINT32 frameW = 0, frameH = 0; // tamano codificado (p. ej. 1920x1088)
        UINT32 dispW = 0, dispH = 0;   // area visible (p. ej. 1920x1080)
        LONG stride = 0;
        bool providesSamples = false;
        DWORD outSize = 0;
        LONGLONG ts = 0;
        bool comInit = false;
    };

    HRESULT SelectNv12Output(Decoder* d)
    {
        for (DWORD i = 0;; i++)
        {
            ComPtr<IMFMediaType> t;
            HRESULT hr = d->mft->GetOutputAvailableType(0, i, &t);
            if (FAILED(hr)) return hr;
            GUID sub = GUID_NULL;
            t->GetGUID(MF_MT_SUBTYPE, &sub);
            if (sub != MFVideoFormat_NV12) continue;

            RETURN_IF_FAILED(d->mft->SetOutputType(0, t.Get(), 0));
            MFGetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, &d->frameW, &d->frameH);
            d->dispW = d->frameW;
            d->dispH = d->frameH;
            MFVideoArea area = {};
            if (SUCCEEDED(t->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof(area), nullptr)) &&
                area.Area.cx > 0 && area.Area.cy > 0)
            {
                d->dispW = (UINT32)area.Area.cx;
                d->dispH = (UINT32)area.Area.cy;
            }
            UINT32 stride = 0;
            d->stride = SUCCEEDED(t->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? (LONG)stride : (LONG)d->frameW;
            if (d->stride < 0) d->stride = -d->stride;

            MFT_OUTPUT_STREAM_INFO info = {};
            RETURN_IF_FAILED(d->mft->GetOutputStreamInfo(0, &info));
            d->providesSamples = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
            d->outSize = info.cbSize;
            return S_OK;
        }
    }

    inline BYTE Clamp(int v) { return (BYTE)(v < 0 ? 0 : (v > 255 ? 255 : v)); }

    // Parametros de composicion de salida (por llamada).
    struct Output
    {
        int rotation;       // 0/90/180/270 en sentido horario
        bool mirror;
        bool fill;          // true: recortar para llenar; false: bandas negras
        BYTE* nv12;         // outW x outH NV12
        UINT32 outW, outH;
        BYTE* preview;      // BGRA (outW/2 x outH/2) o null
        UINT32 srcW, srcH;  // resultado: tamano del origen ya rotado
    };

    // Tabla por eje de salida: indices de origen y fraccion (0..256) para bilineal.
    struct Tap { int i0, i1, f; bool valid; };

    void BuildAxis(Tap* taps, UINT32 outCount, double offset, double scale, double rotLen,
                   bool reverse, int srcCount)
    {
        for (UINT32 t = 0; t < outCount; t++)
        {
            double r = (t + 0.5 - offset) / scale; // coordenada en la imagen rotada
            Tap& tap = taps[t];
            tap.valid = r >= 0 && r < rotLen;
            if (reverse) r = rotLen - r;
            double c = r - 0.5;
            int i0 = (int)floor(c);
            int f = (int)((c - i0) * 256.0 + 0.5);
            if (f >= 256) { f = 0; i0++; }
            int i1 = i0 + 1;
            if (i0 < 0) { i0 = 0; if (i1 < 0) i1 = 0; }
            if (i1 >= srcCount) i1 = srcCount - 1;
            if (i0 >= srcCount) i0 = srcCount - 1;
            tap.i0 = i0; tap.i1 = i1; tap.f = f;
        }
    }

    // Escala/rota/espeja un frame NV12 al lienzo de salida NV12 (bilineal).
    void ComposeNv12(const BYTE* sy, const BYTE* suv, LONG pitch, UINT32 sw, UINT32 sh, Output& o)
    {
        const int rot = ((o.rotation % 360) + 360) % 360;
        const bool swap = rot == 90 || rot == 270;
        const double rw = swap ? sh : sw, rh = swap ? sw : sh; // tamano rotado
        o.srcW = (UINT32)rw; o.srcH = (UINT32)rh;
        const double W = o.outW, H = o.outH;
        const double s = o.fill ? (std::max)(W / rw, H / rh) : (std::min)(W / rw, H / rh);
        const double ox = (W - rw * s) / 2, oy = (H - rh * s) / 2;
        const bool xRev = o.mirror != (rot == 90 || rot == 180);
        const bool yRev = rot == 180 || rot == 270;

        // Ejes de salida: x controla la coordenada u (rotada), y controla v.
        // Sin rotacion 90/270: u -> x de origen, v -> y de origen. Con 90/270 se cruzan.
        static thread_local Tap tx[4096], ty[4096], cx[2048], cy[2048];
        if (o.outW > 4096 || o.outH > 4096) return;
        BuildAxis(tx, o.outW, ox, s, rw, xRev, swap ? (int)sh : (int)sw);
        BuildAxis(ty, o.outH, oy, s, rh, yRev, swap ? (int)sw : (int)sh);
        BuildAxis(cx, o.outW / 2, ox / 2, s, rw / 2, xRev, swap ? (int)sh / 2 : (int)sw / 2);
        BuildAxis(cy, o.outH / 2, oy / 2, s, rh / 2, yRev, swap ? (int)sw / 2 : (int)sh / 2);

        // Luma
        for (UINT32 y = 0; y < o.outH; y++)
        {
            BYTE* dst = o.nv12 + (size_t)y * o.outW;
            const Tap& b = ty[y];
            for (UINT32 x = 0; x < o.outW; x++)
            {
                const Tap& a = tx[x];
                if (!a.valid || !b.valid) { dst[x] = 16; continue; }
                // (px0,px1,fx) sobre columnas de origen; (py0,py1,fy) sobre filas de origen
                const Tap& col = swap ? b : a;
                const Tap& row = swap ? a : b;
                const BYTE* r0 = sy + (size_t)row.i0 * pitch;
                const BYTE* r1 = sy + (size_t)row.i1 * pitch;
                int top = r0[col.i0] * (256 - col.f) + r0[col.i1] * col.f;
                int bot = r1[col.i0] * (256 - col.f) + r1[col.i1] * col.f;
                dst[x] = (BYTE)((top * (256 - row.f) + bot * row.f + 32768) >> 16);
            }
        }
        // Croma (UV intercalado)
        BYTE* uvOut = o.nv12 + (size_t)o.outW * o.outH;
        for (UINT32 y = 0; y < o.outH / 2; y++)
        {
            BYTE* dst = uvOut + (size_t)y * o.outW;
            const Tap& b = cy[y];
            for (UINT32 x = 0; x < o.outW / 2; x++)
            {
                const Tap& a = cx[x];
                if (!a.valid || !b.valid) { dst[2 * x] = 128; dst[2 * x + 1] = 128; continue; }
                const Tap& col = swap ? b : a;
                const Tap& row = swap ? a : b;
                const BYTE* r0 = suv + (size_t)row.i0 * pitch;
                const BYTE* r1 = suv + (size_t)row.i1 * pitch;
                for (int k = 0; k < 2; k++)
                {
                    int top = r0[2 * col.i0 + k] * (256 - col.f) + r0[2 * col.i1 + k] * col.f;
                    int bot = r1[2 * col.i0 + k] * (256 - col.f) + r1[2 * col.i1 + k] * col.f;
                    dst[2 * x + k] = (BYTE)((top * (256 - row.f) + bot * row.f + 32768) >> 16);
                }
            }
        }
    }

    // Vista previa BGRA a mitad de tamano desde el NV12 de salida (BT.601 limitado).
    void PreviewFromNv12(const Output& o)
    {
        const UINT32 pw = o.outW / 2, ph = o.outH / 2;
        const BYTE* yPlane = o.nv12;
        const BYTE* uvPlane = o.nv12 + (size_t)o.outW * o.outH;
        for (UINT32 y = 0; y < ph; y++)
        {
            const BYTE* yr = yPlane + (size_t)(2 * y) * o.outW;
            const BYTE* uvr = uvPlane + (size_t)y * o.outW;
            BYTE* p = o.preview + (size_t)y * pw * 4;
            for (UINT32 x = 0; x < pw; x++)
            {
                int c = 298 * (yr[2 * x] - 16);
                int u = uvr[2 * x] - 128, v = uvr[2 * x + 1] - 128;
                p[0] = Clamp((c + 516 * u + 128) >> 8);
                p[1] = Clamp((c - 100 * u - 208 * v + 128) >> 8);
                p[2] = Clamp((c + 409 * v + 128) >> 8);
                p[3] = 255;
                p += 4;
            }
        }
    }

    HRESULT CopyOutput(Decoder* d, IMFSample* sample, Output& o)
    {
        ComPtr<IMFMediaBuffer> buffer;
        RETURN_IF_FAILED(sample->GetBufferByIndex(0, &buffer));

        ComPtr<IMF2DBuffer> buf2d;
        if (SUCCEEDED(buffer.As(&buf2d)))
        {
            BYTE* scan0 = nullptr;
            LONG pitch = 0;
            RETURN_IF_FAILED(buf2d->Lock2D(&scan0, &pitch));
            if (pitch > 0)
            {
                ComposeNv12(scan0, scan0 + (size_t)pitch * d->frameH, pitch, d->dispW, d->dispH, o);
            }
            buf2d->Unlock2D();
        }
        else
        {
            BYTE* data = nullptr;
            DWORD maxLen = 0, curLen = 0;
            RETURN_IF_FAILED(buffer->Lock(&data, &maxLen, &curLen));
            LONG pitch = d->stride ? d->stride : (LONG)d->frameW;
            if ((size_t)pitch * d->frameH * 3 / 2 <= curLen)
            {
                ComposeNv12(data, data + (size_t)pitch * d->frameH, pitch, d->dispW, d->dispH, o);
            }
            buffer->Unlock();
        }
        if (o.preview) PreviewFromNv12(o);
        return S_OK;
    }

    // Devuelve S_OK si se obtuvo al menos un frame (queda el ultimo en la salida), S_FALSE si no.
    HRESULT DrainOutput(Decoder* d, Output& o)
    {
        bool produced = false;
        for (int i = 0; i < 16; i++)
        {
            MFT_OUTPUT_DATA_BUFFER odb = {};
            odb.dwStreamID = 0;
            ComPtr<IMFSample> ownSample;
            if (!d->providesSamples)
            {
                ComPtr<IMFMediaBuffer> b;
                RETURN_IF_FAILED(MFCreateSample(&ownSample));
                RETURN_IF_FAILED(MFCreateMemoryBuffer(d->outSize ? d->outSize : d->frameW * d->frameH * 3 / 2, &b));
                RETURN_IF_FAILED(ownSample->AddBuffer(b.Get()));
                odb.pSample = ownSample.Get();
            }
            DWORD status = 0;
            HRESULT hr = d->mft->ProcessOutput(0, 1, &odb, &status);
            if (odb.pEvents) odb.pEvents->Release();

            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) break;
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                if (d->providesSamples && odb.pSample) odb.pSample->Release();
                RETURN_IF_FAILED(SelectNv12Output(d));
                continue;
            }
            if (FAILED(hr))
            {
                if (d->providesSamples && odb.pSample) odb.pSample->Release();
                return hr;
            }

            if (odb.pSample)
            {
                HRESULT chr = CopyOutput(d, odb.pSample, o);
                if (d->providesSamples) odb.pSample->Release();
                RETURN_IF_FAILED(chr);
                produced = true;
            }
        }
        return produced ? S_OK : S_FALSE;
    }
}

extern "C" HRESULT __stdcall PwcDecoderCreate(void** handle)
{
    if (!handle) return E_POINTER;
    *handle = nullptr;

    auto* d = new (std::nothrow) Decoder();
    if (!d) return E_OUTOFMEMORY;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    d->comInit = SUCCEEDED(hr);
    hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(hr)) { if (d->comInit) CoUninitialize(); delete d; return hr; }

    auto fail = [&](HRESULT e) { d->mft.Reset(); MFShutdown(); if (d->comInit) CoUninitialize(); delete d; return e; };

    hr = CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d->mft));
    if (FAILED(hr)) return fail(hr);

    ComPtr<IMFAttributes> attrs;
    if (SUCCEEDED(d->mft->GetAttributes(&attrs)))
    {
        attrs->SetUINT32(CODECAPI_AVLowLatencyMode, TRUE);
        attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    }

    ComPtr<IMFMediaType> in;
    if (FAILED(hr = MFCreateMediaType(&in))) return fail(hr);
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (FAILED(hr = d->mft->SetInputType(0, in.Get(), 0))) return fail(hr);
    if (FAILED(hr = SelectNv12Output(d))) return fail(hr);

    d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    *handle = d;
    return S_OK;
}

// Decodifica un paquete H.264 y compone el frame en NV12 (outW x outH) con rotacion/espejo/escala.
// preview (opcional): BGRA de (outW/2 x outH/2). Devuelve S_OK si hubo frame nuevo, S_FALSE si no.
extern "C" HRESULT __stdcall PwcDecoderDecode(void* handle, const BYTE* data, UINT32 length,
                                              int rotation, int mirror, int fill,
                                              BYTE* nv12, UINT32 outW, UINT32 outH,
                                              BYTE* preview, UINT32* srcW, UINT32* srcH)
{
    auto* d = static_cast<Decoder*>(handle);
    if (!d || !data || !length || !nv12 || !srcW || !srcH || (outW & 1) || (outH & 1)) return E_INVALIDARG;
    Output o = { rotation, mirror != 0, fill != 0, nv12, outW, outH, preview, 0, 0 };

    ComPtr<IMFMediaBuffer> buffer;
    RETURN_IF_FAILED(MFCreateMemoryBuffer(length, &buffer));
    BYTE* dst = nullptr;
    RETURN_IF_FAILED(buffer->Lock(&dst, nullptr, nullptr));
    memcpy(dst, data, length);
    buffer->Unlock();
    RETURN_IF_FAILED(buffer->SetCurrentLength(length));

    ComPtr<IMFSample> sample;
    RETURN_IF_FAILED(MFCreateSample(&sample));
    RETURN_IF_FAILED(sample->AddBuffer(buffer.Get()));
    sample->SetSampleTime(d->ts);
    sample->SetSampleDuration(333333);
    d->ts += 333333;

    HRESULT hr = d->mft->ProcessInput(0, sample.Get(), 0);
    bool produced = false;
    if (hr == MF_E_NOTACCEPTING)
    {
        HRESULT dr = DrainOutput(d, o);
        RETURN_IF_FAILED(dr);
        produced = dr == S_OK;
        hr = d->mft->ProcessInput(0, sample.Get(), 0);
    }
    RETURN_IF_FAILED(hr);

    HRESULT dr = DrainOutput(d, o);
    RETURN_IF_FAILED(dr);
    produced = produced || dr == S_OK;
    *srcW = o.srcW;
    *srcH = o.srcH;
    return produced ? S_OK : S_FALSE;
}

extern "C" void __stdcall PwcDecoderDestroy(void* handle)
{
    auto* d = static_cast<Decoder*>(handle);
    if (!d) return;
    if (d->mft)
    {
        d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        d->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        d->mft.Reset();
    }
    MFShutdown();
    if (d->comInit) CoUninitialize();
    delete d;
}
