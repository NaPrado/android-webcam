#include "MediaSource.h"

static const LONGLONG kFrameDuration = 10000000LL / VCAM_FPS; // 100ns

// ============================================================================
// MediaStream
// ============================================================================

MediaStream::MediaStream() { DllAddRef(); }

MediaStream::~MediaStream()
{
    delete _reader;
    DllRelease();
}

STDMETHODIMP MediaStream::QueryInterface(REFIID riid, void** ppv)
{
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEventGenerator) ||
        riid == __uuidof(IMFMediaStream) || riid == __uuidof(IMFMediaStream2))
    {
        *ppv = static_cast<IMFMediaStream2*>(this);
    }
    else if (riid == __uuidof(IKsControl))
    {
        *ppv = static_cast<IKsControl*>(this);
    }
    else
    {
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) MediaStream::AddRef() { return InterlockedIncrement(&_ref); }

STDMETHODIMP_(ULONG) MediaStream::Release()
{
    LONG r = InterlockedDecrement(&_ref);
    if (r == 0) delete this;
    return r;
}

static HRESULT SetStreamAttributes(IMFAttributes* a, DWORD streamId)
{
    RETURN_IF_FAILED(a->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE));
    RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_STREAM_ID, streamId));
    RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1));
    RETURN_IF_FAILED(a->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color));
    return S_OK;
}

HRESULT MediaStream::Initialize(MediaSource* source, DWORD streamId)
{
    if (!source) return E_INVALIDARG;
    SrwGuard lock(_lock);
    _source = source;
    _streamId = streamId;

    RETURN_IF_FAILED(MFCreateAttributes(&_attrs, 10));
    RETURN_IF_FAILED(SetStreamAttributes(_attrs.Get(), streamId));
    RETURN_IF_FAILED(MFCreateEventQueue(&_queue));

    ComPtr<IMFMediaType> type;
    RETURN_IF_FAILED(MFCreateMediaType(&type));
    RETURN_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    RETURN_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_SAMPLE_SIZE, VCAM_FRAME_BYTES));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_DEFAULT_STRIDE, VCAM_WIDTH));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
    RETURN_IF_FAILED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, VCAM_WIDTH, VCAM_HEIGHT));
    RETURN_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, VCAM_FPS, 1));
    RETURN_IF_FAILED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_AVG_BITRATE, VCAM_FRAME_BYTES * 8 * VCAM_FPS));

    IMFMediaType* types[] = { type.Get() };
    RETURN_IF_FAILED(MFCreateStreamDescriptor(streamId, 1, types, &_desc));
    ComPtr<IMFMediaTypeHandler> handler;
    RETURN_IF_FAILED(_desc->GetMediaTypeHandler(&handler));
    RETURN_IF_FAILED(handler->SetCurrentMediaType(type.Get()));
    RETURN_IF_FAILED(SetStreamAttributes(_desc.Get(), streamId));

    _reader = new (std::nothrow) FrameReader();
    if (!_reader) return E_OUTOFMEMORY;
    return S_OK;
}

HRESULT MediaStream::Shutdown()
{
    SrwGuard lock(_lock);
    if (_shutdown) return S_OK;
    _shutdown = true;
    if (_queue) _queue->Shutdown();
    _queue.Reset();
    _source.Reset();
    _desc.Reset();
    _attrs.Reset();
    delete _reader;
    _reader = nullptr;
    return S_OK;
}

HRESULT MediaStream::GetAttributes(IMFAttributes** attrs)
{
    if (!attrs) return E_POINTER;
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _attrs.CopyTo(attrs);
}

STDMETHODIMP MediaStream::GetEvent(DWORD flags, IMFMediaEvent** ev)
{
    ComPtr<IMFMediaEventQueue> q;
    {
        SrwGuard lock(_lock);
        RETURN_IF_FAILED(CheckShutdown());
        q = _queue;
    }
    return q->GetEvent(flags, ev);
}

STDMETHODIMP MediaStream::BeginGetEvent(IMFAsyncCallback* cb, IUnknown* state)
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _queue->BeginGetEvent(cb, state);
}

STDMETHODIMP MediaStream::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** ev)
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _queue->EndGetEvent(result, ev);
}

STDMETHODIMP MediaStream::QueueEvent(MediaEventType type, REFGUID ext, HRESULT status, const PROPVARIANT* value)
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _queue->QueueEventParamVar(type, ext, status, value);
}

STDMETHODIMP MediaStream::GetMediaSource(IMFMediaSource** source)
{
    if (!source) return E_POINTER;
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _source.CopyTo(source);
}

STDMETHODIMP MediaStream::GetStreamDescriptor(IMFStreamDescriptor** desc)
{
    if (!desc) return E_POINTER;
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _desc.CopyTo(desc);
}

STDMETHODIMP MediaStream::RequestSample(IUnknown* token)
{
    // Ritmo aproximado de VCAM_FPS (sin mantener el lock durante la espera).
    {
        LONGLONG now = MFGetSystemTime();
        LONGLONG elapsed = now - _lastSampleTime;
        if (_lastSampleTime != 0 && elapsed >= 0 && elapsed < kFrameDuration)
        {
            DWORD waitMs = (DWORD)((kFrameDuration - elapsed) / 10000);
            if (waitMs > 0 && waitMs <= 40) Sleep(waitMs);
        }
    }

    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    if (_state != MF_STREAM_STATE_RUNNING) return MF_E_INVALIDREQUEST;

    ComPtr<IMFMediaBuffer> buffer;
    RETURN_IF_FAILED(MFCreateMemoryBuffer(VCAM_FRAME_BYTES, &buffer));
    BYTE* data = nullptr;
    DWORD maxLen = 0;
    RETURN_IF_FAILED(buffer->Lock(&data, &maxLen, nullptr));
    _reader->ReadFrame(data);
    buffer->Unlock();
    RETURN_IF_FAILED(buffer->SetCurrentLength(VCAM_FRAME_BYTES));

    ComPtr<IMFSample> sample;
    RETURN_IF_FAILED(MFCreateSample(&sample));
    RETURN_IF_FAILED(sample->AddBuffer(buffer.Get()));
    LONGLONG ts = MFGetSystemTime();
    _lastSampleTime = ts;
    RETURN_IF_FAILED(sample->SetSampleTime(ts));
    RETURN_IF_FAILED(sample->SetSampleDuration(kFrameDuration));
    if (token)
    {
        RETURN_IF_FAILED(sample->SetUnknown(MFSampleExtension_Token, token));
    }
    return _queue->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
}

STDMETHODIMP MediaStream::SetStreamState(MF_STREAM_STATE state)
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    if (state == _state) return S_OK;

    PROPVARIANT pv;
    PropVariantInit(&pv);
    pv.vt = VT_I8;
    pv.hVal.QuadPart = MFGetSystemTime();

    switch (state)
    {
    case MF_STREAM_STATE_RUNNING:
        _state = state;
        return _queue->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, &pv);
    case MF_STREAM_STATE_PAUSED:
        if (_state != MF_STREAM_STATE_RUNNING) return MF_E_INVALID_STATE_TRANSITION;
        _state = state;
        return _queue->QueueEventParamVar(MEStreamPaused, GUID_NULL, S_OK, &pv);
    case MF_STREAM_STATE_STOPPED:
        _state = state;
        return _queue->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, &pv);
    default:
        return MF_E_INVALID_STATE_TRANSITION;
    }
}

STDMETHODIMP MediaStream::GetStreamState(MF_STREAM_STATE* state)
{
    if (!state) return E_POINTER;
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    *state = _state;
    return S_OK;
}

STDMETHODIMP MediaStream::KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*) { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
STDMETHODIMP MediaStream::KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
STDMETHODIMP MediaStream::KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }

// ============================================================================
// MediaSource
// ============================================================================

MediaSource::MediaSource() { DllAddRef(); }

MediaSource::~MediaSource()
{
    for (auto& s : _streams)
    {
        if (s) { s->Shutdown(); s->Release(); s = nullptr; }
    }
    DllRelease();
}

STDMETHODIMP MediaSource::QueryInterface(REFIID riid, void** ppv)
{
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEventGenerator) ||
        riid == __uuidof(IMFMediaSource) || riid == __uuidof(IMFMediaSourceEx))
    {
        *ppv = static_cast<IMFMediaSourceEx*>(this);
    }
    else if (riid == __uuidof(IMFGetService))
    {
        *ppv = static_cast<IMFGetService*>(this);
    }
    else if (riid == __uuidof(IKsControl))
    {
        *ppv = static_cast<IKsControl*>(this);
    }
    else
    {
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) MediaSource::AddRef() { return InterlockedIncrement(&_ref); }

STDMETHODIMP_(ULONG) MediaSource::Release()
{
    LONG r = InterlockedDecrement(&_ref);
    if (r == 0) delete this;
    return r;
}

HRESULT MediaSource::Initialize(IMFAttributes* initialAttributes)
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(MFCreateAttributes(&_attrs, 10));
    if (initialAttributes)
    {
        initialAttributes->CopyAllItems(_attrs.Get());
    }

    // Perfiles de sensor (mejora compatibilidad con apps que los consultan).
    {
        ComPtr<IMFSensorProfileCollection> collection;
        ComPtr<IMFSensorProfile> profile;
        if (SUCCEEDED(MFCreateSensorProfileCollection(&collection)))
        {
            if (SUCCEEDED(MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, &profile)))
            {
                profile->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))");
                collection->AddProfile(profile.Get());
            }
            profile.Reset();
            if (SUCCEEDED(MFCreateSensorProfile(KSCAMERAPROFILE_VideoConferencing, 0, nullptr, &profile)))
            {
                profile->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))");
                collection->AddProfile(profile.Get());
            }
            _attrs->SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, collection.Get());
        }
    }

    RETURN_IF_FAILED(MFCreateEventQueue(&_queue));

    IMFStreamDescriptor* descs[kStreamCount] = {};
    ComPtr<IMFStreamDescriptor> descHolders[kStreamCount];
    for (DWORD i = 0; i < kStreamCount; i++)
    {
        _streams[i] = new (std::nothrow) MediaStream();
        if (!_streams[i]) return E_OUTOFMEMORY;
        RETURN_IF_FAILED(_streams[i]->Initialize(this, i));
        RETURN_IF_FAILED(_streams[i]->GetStreamDescriptor(&descHolders[i]));
        descs[i] = descHolders[i].Get();
    }

    RETURN_IF_FAILED(MFCreatePresentationDescriptor(kStreamCount, descs, &_pd));
    for (DWORD i = 0; i < kStreamCount; i++)
    {
        RETURN_IF_FAILED(_pd->SelectStream(i));
    }
    return S_OK;
}

STDMETHODIMP MediaSource::GetEvent(DWORD flags, IMFMediaEvent** ev)
{
    ComPtr<IMFMediaEventQueue> q;
    {
        SrwGuard lock(_lock);
        RETURN_IF_FAILED(CheckShutdown());
        q = _queue;
    }
    return q->GetEvent(flags, ev);
}

STDMETHODIMP MediaSource::BeginGetEvent(IMFAsyncCallback* cb, IUnknown* state)
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _queue->BeginGetEvent(cb, state);
}

STDMETHODIMP MediaSource::EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** ev)
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _queue->EndGetEvent(result, ev);
}

STDMETHODIMP MediaSource::QueueEvent(MediaEventType type, REFGUID ext, HRESULT status, const PROPVARIANT* value)
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _queue->QueueEventParamVar(type, ext, status, value);
}

STDMETHODIMP MediaSource::GetCharacteristics(DWORD* characteristics)
{
    if (!characteristics) return E_POINTER;
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    *characteristics = MFMEDIASOURCE_IS_LIVE;
    return S_OK;
}

STDMETHODIMP MediaSource::CreatePresentationDescriptor(IMFPresentationDescriptor** pd)
{
    if (!pd) return E_POINTER;
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _pd->Clone(pd);
}

STDMETHODIMP MediaSource::Start(IMFPresentationDescriptor* pd, const GUID* timeFormat, const PROPVARIANT* startPos)
{
    if (!pd || !startPos) return E_INVALIDARG;
    if (timeFormat && *timeFormat != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;

    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());

    DWORD count = 0;
    RETURN_IF_FAILED(pd->GetStreamDescriptorCount(&count));
    if (count != kStreamCount) return E_INVALIDARG;

    bool anySelected = false;
    for (DWORD i = 0; i < count; i++)
    {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        RETURN_IF_FAILED(pd->GetStreamDescriptorByIndex(i, &selected, &sd));
        if (selected) anySelected = true;
    }
    if (!anySelected) return E_INVALIDARG;

    PROPVARIANT startTime;
    PropVariantInit(&startTime);
    startTime.vt = VT_I8;
    startTime.hVal.QuadPart = MFGetSystemTime();
    RETURN_IF_FAILED(_queue->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &startTime));

    for (DWORD i = 0; i < count; i++)
    {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        RETURN_IF_FAILED(pd->GetStreamDescriptorByIndex(i, &selected, &sd));
        DWORD id = 0;
        RETURN_IF_FAILED(sd->GetStreamIdentifier(&id));
        if (id >= kStreamCount) return MF_E_INVALIDSTREAMNUMBER;

        if (selected)
        {
            RETURN_IF_FAILED(_pd->SelectStream(id));
            IUnknown* unk = static_cast<IMFMediaStream2*>(_streams[id]);
            RETURN_IF_FAILED(_queue->QueueEventParamUnk(_wasSelected[id] ? MEUpdatedStream : MENewStream, GUID_NULL, S_OK, unk));
            _wasSelected[id] = true;
            RETURN_IF_FAILED(_streams[id]->SetStreamState(MF_STREAM_STATE_RUNNING));
        }
        else
        {
            _pd->DeselectStream(id);
            _streams[id]->SetStreamState(MF_STREAM_STATE_STOPPED);
        }
    }
    _started = true;
    return S_OK;
}

STDMETHODIMP MediaSource::Stop()
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());

    PROPVARIANT stopTime;
    PropVariantInit(&stopTime);
    stopTime.vt = VT_I8;
    stopTime.hVal.QuadPart = MFGetSystemTime();

    for (DWORD i = 0; i < kStreamCount; i++)
    {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> sd;
        if (SUCCEEDED(_pd->GetStreamDescriptorByIndex(i, &selected, &sd)) && selected)
        {
            _streams[i]->SetStreamState(MF_STREAM_STATE_STOPPED);
        }
    }
    _started = false;
    return _queue->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, &stopTime);
}

STDMETHODIMP MediaSource::Pause()
{
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return MF_E_INVALID_STATE_TRANSITION;
}

STDMETHODIMP MediaSource::Shutdown()
{
    SrwGuard lock(_lock);
    if (_shutdown) return MF_E_SHUTDOWN;
    _shutdown = true;
    if (_queue) _queue->Shutdown();
    _queue.Reset();
    for (auto& s : _streams)
    {
        if (s) { s->Shutdown(); s->Release(); s = nullptr; }
    }
    _pd.Reset();
    _attrs.Reset();
    return S_OK;
}

STDMETHODIMP MediaSource::GetSourceAttributes(IMFAttributes** attrs)
{
    if (!attrs) return E_POINTER;
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    return _attrs.CopyTo(attrs);
}

STDMETHODIMP MediaSource::GetStreamAttributes(DWORD streamId, IMFAttributes** attrs)
{
    if (!attrs) return E_POINTER;
    SrwGuard lock(_lock);
    RETURN_IF_FAILED(CheckShutdown());
    if (streamId >= kStreamCount) return MF_E_INVALIDSTREAMNUMBER;
    return _streams[streamId]->GetAttributes(attrs);
}

STDMETHODIMP MediaSource::SetD3DManager(IUnknown*)
{
    // Entregamos buffers de memoria de sistema; no se usa D3D.
    return S_OK;
}

STDMETHODIMP MediaSource::GetService(REFGUID, REFIID, LPVOID* ppv)
{
    if (ppv) *ppv = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
}

STDMETHODIMP MediaSource::KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*) { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
STDMETHODIMP MediaSource::KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
STDMETHODIMP MediaSource::KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
