#include "MediaSource.h"
#include <strsafe.h>

// IMFActivate que crea la MediaSource. Es el objeto COM que instancia el Frame Server.
class Activate : public IMFActivate
{
public:
    Activate() { DllAddRef(); }

    HRESULT Initialize() { return MFCreateAttributes(&_attrs, 4); }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAttributes) || riid == __uuidof(IMFActivate))
        {
            *ppv = static_cast<IMFActivate*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&_ref); }
    STDMETHODIMP_(ULONG) Release() override
    {
        LONG r = InterlockedDecrement(&_ref);
        if (r == 0) delete this;
        return r;
    }

    // IMFActivate
    STDMETHODIMP ActivateObject(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        SrwGuard lock(_lock);
        if (!_source)
        {
            MediaSource* source = new (std::nothrow) MediaSource();
            if (!source) return E_OUTOFMEMORY;
            HRESULT hr = source->Initialize(_attrs.Get());
            if (FAILED(hr)) { source->Release(); return hr; }
            _source.Attach(static_cast<IMFMediaSourceEx*>(source));
        }
        return _source->QueryInterface(riid, ppv);
    }
    STDMETHODIMP ShutdownObject() override
    {
        SrwGuard lock(_lock);
        if (_source) { _source->Shutdown(); _source.Reset(); }
        return S_OK;
    }
    STDMETHODIMP DetachObject() override
    {
        SrwGuard lock(_lock);
        _source.Reset();
        return S_OK;
    }

    // IMFAttributes (delegado)
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { return _attrs->GetItem(k, v); }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return _attrs->GetItemType(k, t); }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override { return _attrs->CompareItem(k, v, r); }
    STDMETHODIMP Compare(IMFAttributes* a, MF_ATTRIBUTES_MATCH_TYPE m, BOOL* r) override { return _attrs->Compare(a, m, r); }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { return _attrs->GetUINT32(k, v); }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { return _attrs->GetUINT64(k, v); }
    STDMETHODIMP GetDouble(REFGUID k, double* v) override { return _attrs->GetDouble(k, v); }
    STDMETHODIMP GetGUID(REFGUID k, GUID* v) override { return _attrs->GetGUID(k, v); }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32* l) override { return _attrs->GetStringLength(k, l); }
    STDMETHODIMP GetString(REFGUID k, LPWSTR v, UINT32 s, UINT32* l) override { return _attrs->GetString(k, v, s, l); }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* l) override { return _attrs->GetAllocatedString(k, v, l); }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32* s) override { return _attrs->GetBlobSize(k, s); }
    STDMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 s, UINT32* l) override { return _attrs->GetBlob(k, b, s, l); }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* s) override { return _attrs->GetAllocatedBlob(k, b, s); }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID riid, LPVOID* p) override { return _attrs->GetUnknown(k, riid, p); }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return _attrs->SetItem(k, v); }
    STDMETHODIMP DeleteItem(REFGUID k) override { return _attrs->DeleteItem(k); }
    STDMETHODIMP DeleteAllItems() override { return _attrs->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return _attrs->SetUINT32(k, v); }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return _attrs->SetUINT64(k, v); }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return _attrs->SetDouble(k, v); }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return _attrs->SetGUID(k, v); }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR v) override { return _attrs->SetString(k, v); }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 s) override { return _attrs->SetBlob(k, b, s); }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown* u) override { return _attrs->SetUnknown(k, u); }
    STDMETHODIMP LockStore() override { return _attrs->LockStore(); }
    STDMETHODIMP UnlockStore() override { return _attrs->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32* c) override { return _attrs->GetCount(c); }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return _attrs->GetItemByIndex(i, k, v); }
    STDMETHODIMP CopyAllItems(IMFAttributes* d) override { return _attrs->CopyAllItems(d); }

private:
    ~Activate() { DllRelease(); }

    volatile LONG _ref = 1;
    SRWLOCK _lock = SRWLOCK_INIT;
    ComPtr<IMFAttributes> _attrs;
    ComPtr<IMFMediaSourceEx> _source;
};

// ============================================================================
// Class factory
// ============================================================================

class ClassFactory : public IClassFactory
{
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory))
        {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { DllAddRef(); return 2; }
    STDMETHODIMP_(ULONG) Release() override { DllRelease(); return 1; }

    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        Activate* a = new (std::nothrow) Activate();
        if (!a) return E_OUTOFMEMORY;
        HRESULT hr = a->Initialize();
        if (SUCCEEDED(hr)) hr = a->QueryInterface(riid, ppv);
        a->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) override
    {
        if (lock) DllAddRef(); else DllRelease();
        return S_OK;
    }
};

static ClassFactory g_factory;

// ============================================================================
// Exports COM
// ============================================================================

HMODULE g_hModule = nullptr;
volatile LONG g_objectCount = 0;

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_hModule = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* ppv)
{
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (clsid != CLSID_PhoneWebcamSource) return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(riid, ppv);
}

STDAPI DllCanUnloadNow()
{
    return g_objectCount == 0 ? S_OK : S_FALSE;
}

static void ClsidKeyPath(wchar_t* buf, size_t cch)
{
    wchar_t clsid[64];
    StringFromGUID2(CLSID_PhoneWebcamSource, clsid, ARRAYSIZE(clsid));
    StringCchPrintfW(buf, cch, L"SOFTWARE\\Classes\\CLSID\\%s", clsid);
}

STDAPI DllRegisterServer()
{
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(g_hModule, path, ARRAYSIZE(path));
    if (len == 0 || len >= ARRAYSIZE(path)) return HRESULT_FROM_WIN32(GetLastError());

    wchar_t key[256], inproc[300];
    ClsidKeyPath(key, ARRAYSIZE(key));
    StringCchPrintfW(inproc, ARRAYSIZE(inproc), L"%s\\InprocServer32", key);

    const wchar_t* name = L"Phone Webcam Source";
    LSTATUS st = RegSetKeyValueW(HKEY_LOCAL_MACHINE, key, nullptr, REG_SZ, name, (DWORD)((wcslen(name) + 1) * sizeof(wchar_t)));
    if (st != ERROR_SUCCESS) return HRESULT_FROM_WIN32(st);
    st = RegSetKeyValueW(HKEY_LOCAL_MACHINE, inproc, nullptr, REG_SZ, path, (DWORD)((wcslen(path) + 1) * sizeof(wchar_t)));
    if (st != ERROR_SUCCESS) return HRESULT_FROM_WIN32(st);
    const wchar_t* model = L"Both";
    st = RegSetKeyValueW(HKEY_LOCAL_MACHINE, inproc, L"ThreadingModel", REG_SZ, model, (DWORD)((wcslen(model) + 1) * sizeof(wchar_t)));
    return HRESULT_FROM_WIN32(st);
}

STDAPI DllUnregisterServer()
{
    wchar_t key[256];
    ClsidKeyPath(key, ARRAYSIZE(key));
    LSTATUS st = RegDeleteTreeW(HKEY_LOCAL_MACHINE, key);
    if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    return HRESULT_FROM_WIN32(st);
}

// ============================================================================
// API de control usada por la app de Windows (P/Invoke)
// ============================================================================

static IMFVirtualCamera* g_vcam = nullptr;
static bool g_mfStarted = false;

extern "C" HRESULT __stdcall PwcIsSupported()
{
    BOOL supported = FALSE;
    HRESULT hr = MFIsVirtualCameraTypeSupported(MFVirtualCameraType_SoftwareCameraSource, &supported);
    if (FAILED(hr)) return hr;
    return supported ? S_OK : S_FALSE;
}

extern "C" HRESULT __stdcall PwcStartVirtualCamera(LPCWSTR friendlyName)
{
    if (g_vcam) return S_OK;
    if (!g_mfStarted)
    {
        RETURN_IF_FAILED(MFStartup(MF_VERSION));
        g_mfStarted = true;
    }
    wchar_t clsid[64];
    StringFromGUID2(CLSID_PhoneWebcamSource, clsid, ARRAYSIZE(clsid));

    IMFVirtualCamera* cam = nullptr;
    RETURN_IF_FAILED(MFCreateVirtualCamera(
        MFVirtualCameraType_SoftwareCameraSource,
        MFVirtualCameraLifetime_Session,
        MFVirtualCameraAccess_CurrentUser,
        friendlyName && *friendlyName ? friendlyName : L"Phone Webcam",
        clsid,
        nullptr, 0,
        &cam));
    HRESULT hr = cam->Start(nullptr);
    if (FAILED(hr))
    {
        cam->Shutdown();
        cam->Release();
        return hr;
    }
    g_vcam = cam;
    return S_OK;
}

extern "C" HRESULT __stdcall PwcStopVirtualCamera()
{
    if (!g_vcam) return S_OK;
    g_vcam->Stop();
    g_vcam->Remove();
    g_vcam->Shutdown();
    g_vcam->Release();
    g_vcam = nullptr;
    return S_OK;
}
