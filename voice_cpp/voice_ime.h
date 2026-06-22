// voice_ime.h - V2: Minimal TSF shell, text via SendInput
#pragma once

#include <windows.h>
#include <msctf.h>
#include <string>
#include <atomic>

// Exported so dllmain.cpp can check before unloading DLL
extern std::atomic<bool> g_workerActive;

class CVoiceIME : public ITfTextInputProcessorEx,
                  public ITfThreadMgrEventSink {
public:
    CVoiceIME();
    ~CVoiceIME();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor
    STDMETHODIMP Activate(ITfThreadMgr* pThreadMgr, TfClientId tfClientId) override;
    STDMETHODIMP Deactivate() override;

    // ITfTextInputProcessorEx
    STDMETHODIMP ActivateEx(ITfThreadMgr* pThreadMgr, TfClientId tfClientId, DWORD dwFlags) override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pDocMgr) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pDocMgr) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* pDocMgr, ITfDocumentMgr* pPrev) override;
    STDMETHODIMP OnPushContext(ITfContext* pContext) override;
    STDMETHODIMP OnPopContext(ITfContext* pContext) override;

    // Called by global worker when text is recognized
    static void OnTextRecognized(const std::wstring& text);

private:
    LONG m_ref = 1;
    TfClientId m_tfClientId = TF_CLIENTID_NULL;
    ITfThreadMgr* m_pThreadMgr = nullptr;
    DWORD m_dwCookie = TF_INVALID_COOKIE;
};
