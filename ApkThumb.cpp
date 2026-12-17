// ApkThumb.cpp - Explorer shell extension: per-file launcher icon + thumbnail provider
#include "ApkCore.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <thumbcache.h>

#include <cwchar>
#include <new>
#include <string>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

static const CLSID CLSID_ApkThumb = {
    0x7a9e1f62, 0x3c4b, 0x4d8a, { 0x9e, 0x11, 0x5f, 0x2c, 0x8b, 0x0a, 0x6d, 0x34 }
};
static const wchar_t* CLSID_STR = L"{7A9E1F62-3C4B-4D8A-9E11-5F2C8B0A6D34}";
static const wchar_t* PROGID = L"ApkInfo.File";

static volatile LONG g_objects = 0;
static volatile LONG g_locks = 0;
static HMODULE g_hModule = nullptr;

class CApkThumb : public IExtractIconW,
                  public IPersistFile,
                  public IInitializeWithFile,
                  public IThumbnailProvider {
    volatile LONG m_ref = 1;
    std::wstring m_path;

public:
    CApkThumb() { InterlockedIncrement(&g_objects); }
    ~CApkThumb() { InterlockedDecrement(&g_objects); }

    // ----- IUnknown -----
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown)
            *ppv = static_cast<IUnknown*>(static_cast<IExtractIconW*>(this));
        else if (riid == IID_IExtractIconW)
            *ppv = static_cast<IExtractIconW*>(this);
        else if (riid == IID_IPersist)
            *ppv = static_cast<IPersist*>(this);
        else if (riid == IID_IPersistFile)
            *ppv = static_cast<IPersistFile*>(this);
        else if (riid == IID_IInitializeWithFile)
            *ppv = static_cast<IInitializeWithFile*>(this);
        else if (riid == IID_IThumbnailProvider)
            *ppv = static_cast<IThumbnailProvider*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return (ULONG)InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() {
        ULONG r = (ULONG)InterlockedDecrement(&m_ref);
        if (!r) delete this;
        return r;
    }

    // ----- IExtractIconW -----
    STDMETHODIMP GetIconLocation(UINT, LPWSTR szIconFile, UINT cchMax,
                                 int* piIndex, UINT* pwFlags) {
        if (szIconFile && cchMax) szIconFile[0] = L'\0';
        if (piIndex) *piIndex = 0;
        // GIL_NOTFILENAME forces Explorer to call Extract(); GIL_DONTCACHE avoids
        // Explorer caching an icon that actually depends on the APK contents.
        if (pwFlags) *pwFlags = GIL_NOTFILENAME | GIL_DONTCACHE;
        return S_OK;
    }

    STDMETHODIMP Extract(LPCWSTR, UINT, HICON* phiconLarge,
                         HICON* phiconSmall, UINT nIconSize) {
        if (!phiconLarge && !phiconSmall) return E_POINTER;
        if (m_path.empty()) return E_FAIL;
        UINT big = HIWORD(nIconSize) ? HIWORD(nIconSize) : LOWORD(nIconSize);
        UINT smallSize = LOWORD(nIconSize) ? LOWORD(nIconSize) : big;
        if (big < 16) big = 32;
        if (smallSize < 16) smallSize = 16;

        apkcore::RasterImage img;
        if (!apkcore::ExtractLauncherIcon(m_path, (int)big, img)) return E_FAIL;
        HICON h = apkcore::CreateIconFromImage(img);
        if (phiconLarge) *phiconLarge = h;
        else if (phiconSmall) *phiconSmall = h;
        else { if (h) DestroyIcon(h); return S_OK; }

        if (phiconLarge && phiconSmall) {
            apkcore::RasterImage s;
            *phiconSmall = apkcore::ExtractLauncherIcon(m_path, (int)smallSize, s)
                ? apkcore::CreateIconFromImage(s) : nullptr;
        }
        return S_OK;
    }

    // ----- IPersist -----
    STDMETHODIMP GetClassID(CLSID* p) {
        if (!p) return E_POINTER;
        *p = CLSID_ApkThumb;
        return S_OK;
    }

    // ----- IPersistFile -----
    STDMETHODIMP IsDirty() { return S_FALSE; }
    STDMETHODIMP Load(LPCOLESTR f, DWORD) {
        if (!f) return E_INVALIDARG;
        m_path = f;
        return S_OK;
    }
    STDMETHODIMP Save(LPCOLESTR, BOOL) { return E_NOTIMPL; }
    STDMETHODIMP SaveCompleted(LPCOLESTR) { return S_OK; }
    STDMETHODIMP GetCurFile(LPOLESTR* ppsz) {
        if (!ppsz) return E_POINTER;
        *ppsz = nullptr;
        return E_NOTIMPL;
    }

    // ----- IInitializeWithFile -----
    STDMETHODIMP Initialize(LPCWSTR f, DWORD) {
        if (!f) return E_INVALIDARG;
        m_path = f;
        return S_OK;
    }

    // ----- IThumbnailProvider -----
    STDMETHODIMP GetThumbnail(UINT cx, HBITMAP* phbmp, WTS_ALPHATYPE* pAlpha) {
        if (!phbmp) return E_POINTER;
        *phbmp = nullptr;
        if (pAlpha) *pAlpha = WTSAT_ARGB;
        if (m_path.empty()) return E_FAIL;
        int size = cx > 0 ? (int)cx : 96;
        apkcore::RasterImage img;
        if (!apkcore::ExtractLauncherIcon(m_path, size, img)) return E_FAIL;
        *phbmp = apkcore::CreateBitmapFromImage(img);
        return *phbmp ? S_OK : E_FAIL;
    }
};

class CFactory : public IClassFactory {
    volatile LONG m_ref = 1;
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IClassFactory)
            *ppv = static_cast<IClassFactory*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return (ULONG)InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() {
        ULONG r = (ULONG)InterlockedDecrement(&m_ref);
        if (!r) delete this;
        return r;
    }
    STDMETHODIMP CreateInstance(IUnknown* pOuter, REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (pOuter) return CLASS_E_NOAGGREGATION;
        CApkThumb* o = new (std::nothrow) CApkThumb();
        if (!o) return E_OUTOFMEMORY;
        HRESULT hr = o->QueryInterface(riid, ppv);
        o->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL f) {
        if (f) InterlockedIncrement(&g_locks);
        else InterlockedDecrement(&g_locks);
        return S_OK;
    }
};

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (clsid != CLSID_ApkThumb) return CLASS_E_CLASSNOTAVAILABLE;
    CFactory* f = new (std::nothrow) CFactory();
    if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(riid, ppv);
    f->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return (g_objects == 0 && g_locks == 0) ? S_OK : S_FALSE;
}

static bool SetRegString(HKEY root, const wchar_t* sub, const wchar_t* name, const wchar_t* val) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, sub, 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)val,
        (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

static std::wstring ModulePath() {
    wchar_t p[MAX_PATH] = {};
    GetModuleFileNameW(g_hModule, p, MAX_PATH);
    return std::wstring(p);
}

STDAPI DllRegisterServer() {
    std::wstring dll = ModulePath();
    std::wstring clsRoot = std::wstring(L"Software\\Classes\\CLSID\\") + CLSID_STR;
    std::wstring prog = std::wstring(L"Software\\Classes\\") + PROGID;

    SetRegString(HKEY_CURRENT_USER, clsRoot.c_str(), nullptr, L"APK Launcher Icon Extension");
    std::wstring inproc = clsRoot + L"\\InprocServer32";
    SetRegString(HKEY_CURRENT_USER, inproc.c_str(), nullptr, dll.c_str());
    SetRegString(HKEY_CURRENT_USER, inproc.c_str(), L"ThreadingModel", L"Apartment");

    SetRegString(HKEY_CURRENT_USER, prog.c_str(), nullptr, L"APK Application");
    SetRegString(HKEY_CURRENT_USER, (prog + L"\\ShellEx\\IconHandler").c_str(), nullptr, CLSID_STR);
    SetRegString(HKEY_CURRENT_USER,
        (prog + L"\\ShellEx\\{e357fccd-a995-4576-b01f-234630154e96}").c_str(), nullptr, CLSID_STR);
    SetRegString(HKEY_CURRENT_USER, L"Software\\Classes\\.apk", nullptr, PROGID);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

STDAPI DllUnregisterServer() {
    std::wstring clsRoot = std::wstring(L"Software\\Classes\\CLSID\\") + CLSID_STR;
    RegDeleteTreeW(HKEY_CURRENT_USER, clsRoot.c_str());
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return S_OK;
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = h;
        DisableThreadLibraryCalls(h);
    }
    return TRUE;
}
