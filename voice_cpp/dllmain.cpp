// dllmain.cpp - TSF IME DLL entry point & COM registration
#include <windows.h>
#include <ole2.h>
#include <shlwapi.h>
#include <strsafe.h>
#include "log.h"

// CLSID and GUID for our IME - {A1B2C3D4-E5F6-8890-ABCD-EF1234567890}
// NOTE: Data3 first nibble must be 8/9/A/B per RFC 4122 variant bits
static const CLSID CLSID_VoiceIME = {
    0xA1B2C3D4, 0xE5F6, 0x8890,
    {0xAB, 0xCD, 0xEF, 0x12, 0x34, 0x56, 0x78, 0x90}
};

// TIP GUID for Text Services Framework
// {B2C3D4E5-F6A7-8901-BCDE-F12345678901}
static const GUID GUID_TIP_VoiceIME = {
    0xB2C3D4E5, 0xF6A7, 0x8901,
    {0xBC, 0xDE, 0xF1, 0x23, 0x45, 0x67, 0x89, 0x01}
};

// Profile GUID
// {C3D4E5F6-A7B8-9012-CDEF-123456789012}
static const GUID GUID_PROFILE = {
    0xC3D4E5F6, 0xA7B8, 0x9012,
    {0xCD, 0xEF, 0x12, 0x34, 0x56, 0x78, 0x90, 0x12}
};

HINSTANCE g_hInst = nullptr;
LONG g_cRefDll = 0;

BOOL APIENTRY DllMain(HINSTANCE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInst = hModule;
        DisableThreadLibraryCalls(hModule);
        WCHAR dllPath[MAX_PATH];
        GetModuleFileNameW(hModule, dllPath, MAX_PATH);
        std::wstring ws(dllPath);
        auto pos = ws.rfind(L'\\');
        LogInit(pos != std::wstring::npos ? ws.substr(0, pos) : L".");
        Log("DLL", "DLL_PROCESS_ATTACH");
    } else if (reason == DLL_PROCESS_DETACH) {
        Log("DLL", "DLL_PROCESS_DETACH");
    }
    return TRUE;
}

// COM class factory
#include "voice_ime.h"

class CVoiceIMEClassFactory : public IClassFactory {
public:
    CVoiceIMEClassFactory() { InterlockedIncrement(&g_cRefDll); }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG r = InterlockedDecrement(&m_ref);
        if (r == 0) {
            InterlockedDecrement(&g_cRefDll);
            delete this;
        }
        return r;
    }
    STDMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        Log("Factory", "CreateInstance called");
        CVoiceIME* pIME = new (std::nothrow) CVoiceIME();
        if (!pIME) { Log("Factory", "CreateInstance FAILED: out of memory"); return E_OUTOFMEMORY; }
        HRESULT hr = pIME->QueryInterface(riid, ppv);
        pIME->Release();
        Log("Factory", "CreateInstance hr=0x%08X", hr);
        return hr;
    }
    STDMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) InterlockedIncrement(&g_cRefDll);
        else InterlockedDecrement(&g_cRefDll);
        return S_OK;
    }
private:
    LONG m_ref = 1;
};

STDAPI DllCanUnloadNow() {
    bool active = g_workerActive.load();
    Log("DLL", "DllCanUnloadNow: refs=%d worker=%d", g_cRefDll, active);
    if (active) return S_FALSE;  // worker still running, cannot unload
    return g_cRefDll <= 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    Log("DLL", "DllGetClassObject");
    if (!IsEqualCLSID(rclsid, CLSID_VoiceIME)) {
        Log("DLL", "DllGetClassObject: wrong CLSID");
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    CVoiceIMEClassFactory* pFactory = new (std::nothrow) CVoiceIMEClassFactory();
    if (!pFactory) return E_OUTOFMEMORY;

    HRESULT hr = pFactory->QueryInterface(riid, ppv);
    pFactory->Release();
    Log("DLL", "DllGetClassObject hr=0x%08X", hr);
    return hr;
}

// Register the IME with TSF
STDAPI DllRegisterServer() {
    Log("REG", "DllRegisterServer START");
    HKEY hKey;
    WCHAR szPath[MAX_PATH];
    GetModuleFileNameW(g_hInst, szPath, MAX_PATH);
    Log("REG", "DLL path: %S", szPath);

    // 1. Register CLSID
    WCHAR clsidStr[64];
    StringFromGUID2(CLSID_VoiceIME, clsidStr, 64);
    WCHAR key[512];
    StringCchPrintfW(key, 512, L"CLSID\\%s", clsidStr);
    RegCreateKeyExW(HKEY_CLASSES_ROOT, key, 0, nullptr, 0,
        KEY_WRITE, nullptr, &hKey, nullptr);
    RegSetValueExW(hKey, nullptr, 0, REG_SZ,
        (BYTE*)L"Voice Input Method", sizeof(L"Voice Input Method"));
    RegCloseKey(hKey);
    Log("REG", "Step 1/4: CLSID registered");

    StringCchPrintfW(key, 512, L"CLSID\\%s\\InprocServer32", clsidStr);
    RegCreateKeyExW(HKEY_CLASSES_ROOT, key, 0, nullptr, 0,
        KEY_WRITE, nullptr, &hKey, nullptr);
    RegSetValueExW(hKey, nullptr, 0, REG_SZ,
        (BYTE*)szPath, (DWORD)(wcslen(szPath) + 1) * sizeof(WCHAR));
    RegSetValueExW(hKey, L"ThreadingModel", 0, REG_SZ,
        (BYTE*)L"Apartment", 20);
    RegCloseKey(hKey);
    Log("REG", "Step 2/4: InprocServer32 registered");

    // 2. Register text service (TSF profile)
    WCHAR profileKey[512];
    WCHAR tipStr[64];
    StringFromGUID2(GUID_TIP_VoiceIME, tipStr, 64);
    StringCchPrintfW(profileKey, 512,
        L"CLSID\\%s\\Profiles\\%s", clsidStr, tipStr);
    RegCreateKeyExW(HKEY_CLASSES_ROOT, profileKey, 0, nullptr, 0,
        KEY_WRITE, nullptr, &hKey, nullptr);
    RegCloseKey(hKey);
    Log("REG", "Step 3/4: TSF profile registered");

    // 3. Register with TSF category
    StringCchPrintfW(key, 512,
        L"CLSID\\%s\\Implemented Categories\\{34745C63-B2F0-4784-8B67-5E12C8701A31}",
        clsidStr);
    RegCreateKeyExW(HKEY_CLASSES_ROOT, key, 0, nullptr, 0,
        KEY_WRITE, nullptr, &hKey, nullptr);
    RegCloseKey(hKey);

    // 4. Register with TSF using ITfInputProcessorProfiles (compatible with all Win versions)
    Log("REG", "Step 4/4: calling AddLanguageProfile...");
    ITfInputProcessorProfiles* pProfiles = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
        CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfiles,
        (void**)&pProfiles);
    if (SUCCEEDED(hr) && pProfiles) {
        hr = pProfiles->AddLanguageProfile(CLSID_VoiceIME, 0x0804, GUID_PROFILE,
            L"\u8bed\u97f3\u8f93\u5165", 4,   // 语音输入
            nullptr, 0, 0);
        Log("REG", "AddLanguageProfile hr=0x%08X", hr);

        // EnableLanguageProfile: activates the TIP
        hr = pProfiles->EnableLanguageProfile(CLSID_VoiceIME, 0x0804, GUID_PROFILE, TRUE);
        Log("REG", "EnableLanguageProfile hr=0x%08X", hr);

        // EnableLanguageProfileByDefault: makes it default for this CLSID
        hr = pProfiles->EnableLanguageProfileByDefault(CLSID_VoiceIME, 0x0804, GUID_PROFILE, TRUE);
        Log("REG", "EnableByDefault hr=0x%08X", hr);

        pProfiles->Release();
    } else {
        Log("REG", "CoCreateInstance(ITfInputProcessorProfiles) FAILED hr=0x%08X", hr);
    }

    // 5. Register with ITfCategoryMgr for keyboard category
    Log("REG", "Step 5/5: calling ITfCategoryMgr::RegisterCategory...");
    ITfCategoryMgr* pCatMgr = nullptr;
    hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr,
        CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr, (void**)&pCatMgr);
    if (SUCCEEDED(hr) && pCatMgr) {
        hr = pCatMgr->RegisterCategory(CLSID_VoiceIME,
            GUID_TFCAT_TIP_KEYBOARD, CLSID_VoiceIME);
        Log("REG", "RegisterCategory(KEYBOARD) hr=0x%08X", hr);
        hr = pCatMgr->RegisterCategory(CLSID_VoiceIME,
            GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER, CLSID_VoiceIME);
        Log("REG", "RegisterCategory(DISPLAY) hr=0x%08X", hr);
        pCatMgr->Release();
    } else {
        Log("REG", "CoCreateInstance(ITfCategoryMgr) FAILED hr=0x%08X", hr);
    }

    Log("REG", "DllRegisterServer DONE");
    return S_OK;
}

STDAPI DllUnregisterServer() {
    Log("REG", "DllUnregisterServer START");
    WCHAR clsidStr[64];
    StringFromGUID2(CLSID_VoiceIME, clsidStr, 64);

    // Remove profile
    Log("REG", "Calling UnregisterProfile...");
    ITfInputProcessorProfileMgr* pProfileMgr = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
        CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfileMgr,
        (void**)&pProfileMgr);
    if (SUCCEEDED(hr) && pProfileMgr) {
        hr = pProfileMgr->UnregisterProfile(CLSID_VoiceIME, 0x0804,
            GUID_PROFILE, 0);
        Log("REG", "UnregisterProfile hr=0x%08X", hr);
        pProfileMgr->Release();
    } else {
        Log("REG", "CoCreateInstance(ITfInputProcessorProfileMgr) FAILED hr=0x%08X", hr);
    }

    // Delete registry keys
    WCHAR key[512];
    StringCchPrintfW(key, 512, L"CLSID\\%s", clsidStr);
    LONG lr = SHDeleteKeyW(HKEY_CLASSES_ROOT, key);
    Log("REG", "SHDeleteKey result=%d", lr);

    // Unregister categories
    Log("REG", "UnregisterCategory...");
    ITfCategoryMgr* pCatMgr = nullptr;
    HRESULT hr2 = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr,
        CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr, (void**)&pCatMgr);
    if (SUCCEEDED(hr2) && pCatMgr) {
        pCatMgr->UnregisterCategory(CLSID_VoiceIME,
            GUID_TFCAT_TIP_KEYBOARD, CLSID_VoiceIME);
        pCatMgr->UnregisterCategory(CLSID_VoiceIME,
            GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER, CLSID_VoiceIME);
        pCatMgr->Release();
    }
    Log("REG", "DllUnregisterServer DONE");

    return S_OK;
}
