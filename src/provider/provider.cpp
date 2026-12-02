// FaceLock Credential Provider (loaded by LogonUI as SYSTEM)
//
// * Adds a "Face Unlock" tile. It is NOT a credential-provider filter: Windows PIN, password and
//   Windows Hello tiles stay available, and Safe Mode never loads this DLL.
// * Selecting the tile starts FaceLockAuth.exe (same folder). It talks back over an anonymous pipe
//   ("STATUS ..." lines) and its exit code. On success the sealed credential is decrypted and handed
//   to Windows for a normal sign-in; no button press is required (auto-submit via CredentialsChanged).
// * No service, no background thread after a scan, no presence detection, no auto-lock.
//
// Review notes (defects fixed relative to v1): scan-generation counter so a stale worker can never
// report a result for a newer scan; credential events are never invoked while holding a lock; worker
// threads hold a DLL reference so LogonUI cannot unload the module under them; a verified scan is
// consumed exactly once (no re-scan after serialization); every COM entry point is exception-guarded.

#include "../win/win_common.h"
#include <credentialprovider.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <wtsapi32.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <new>
#include <thread>

static HINSTANCE g_inst = nullptr;
static std::atomic<long> g_dllRefs{0};

// {7E3B1A52-4C0D-4D88-9B6F-2A1E5C9D0F31}
static const GUID CLSID_FaceLockProvider = {0x7e3b1a52, 0x4c0d, 0x4d88, {0x9b, 0x6f, 0x2a, 0x1e, 0x5c, 0x9d, 0x0f, 0x31}};
static const wchar_t* kClsidStr = L"{7E3B1A52-4C0D-4D88-9B6F-2A1E5C9D0F31}";
static const GUID kGuidLogo  = {0x2d837775, 0xf6cd, 0x464e, {0xa7, 0x45, 0x48, 0x2f, 0xd0, 0xb4, 0x74, 0x93}};
static const GUID kGuidLabel = {0x286bbff3, 0xbad4, 0x438f, {0xb0, 0x07, 0x79, 0xb7, 0x26, 0x7c, 0x3d, 0x48}};
static const GUID kGuidNone  = {0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0}};

enum FIELD_ID { FID_IMAGE = 0, FID_TITLE, FID_STATUS, FID_RETRY, FID_SUBMIT, FID_COUNT };
static const CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR kFields[FID_COUNT] = {
    {FID_IMAGE,  CPFT_TILE_IMAGE,    (LPWSTR)L"Image",       kGuidLogo},
    {FID_TITLE,  CPFT_LARGE_TEXT,    (LPWSTR)L"Face Unlock", kGuidLabel},
    {FID_STATUS, CPFT_SMALL_TEXT,    (LPWSTR)L"Status",      kGuidNone},
    {FID_RETRY,  CPFT_COMMAND_LINK,  (LPWSTR)L"Retry",       kGuidNone},
    {FID_SUBMIT, CPFT_SUBMIT_BUTTON, (LPWSTR)L"Sign in",     kGuidNone},
};

#define FL_TRY try {
#define FL_CATCH } catch (...) { return E_FAIL; }

static std::wstring ModuleDir() {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(g_inst, p, MAX_PATH); PathRemoveFileSpecW(p); return p;
}
static std::wstring Widen(const std::string& s) { return fl::FromUtf8(s); }

static HBITMAP MakeTileBitmap() {                   // logo from the DLL's resources; plain fallback if missing
    HBITMAP b = (HBITMAP)LoadImageW(g_inst, MAKEINTRESOURCEW(101), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
    if (b) return b;
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    b = CreateCompatibleBitmap(screen, 128, 128);
    HGDIOBJ old = SelectObject(dc, b); HBRUSH br = CreateSolidBrush(RGB(60, 70, 160)); RECT r{0, 0, 128, 128};
    FillRect(dc, &r, br); DeleteObject(br); SelectObject(dc, old); DeleteDC(dc); ReleaseDC(nullptr, screen);
    return b;
}

static HRESULT PackLogon(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, const std::wstring& domain, const std::wstring& user,
                         const std::wstring& pass, BYTE** ppb, DWORD* pcb) {
    size_t cbD = domain.size() * 2, cbU = user.size() * 2, cbP = pass.size() * 2;
    if (cbD > 0xFFFE || cbU > 0xFFFE || cbP > 0xFFFE) return E_INVALIDARG;
    DWORD total = (DWORD)(sizeof(KERB_INTERACTIVE_UNLOCK_LOGON) + cbD + cbU + cbP);
    BYTE* buf = (BYTE*)CoTaskMemAlloc(total); if (!buf) return E_OUTOFMEMORY;
    ZeroMemory(buf, total);
    auto* k = (KERB_INTERACTIVE_UNLOCK_LOGON*)buf; BYTE* p = buf + sizeof(*k);
    auto put = [&](UNICODE_STRING& us, const std::wstring& s, size_t cb) {
        us.Length = (USHORT)cb; us.MaximumLength = (USHORT)cb; us.Buffer = (PWSTR)(ULONG_PTR)(p - buf);   // offset form
        memcpy(p, s.data(), cb); p += cb;
    };
    put(k->Logon.LogonDomainName, domain, cbD); put(k->Logon.UserName, user, cbU); put(k->Logon.Password, pass, cbP);
    k->Logon.MessageType = (cpus == CPUS_UNLOCK_WORKSTATION) ? KerbWorkstationUnlockLogon : KerbInteractiveLogon;
    *ppb = buf; *pcb = total; return S_OK;
}
static HRESULT NegotiatePackage(ULONG* pkg) {
    HANDLE h = nullptr; if (LsaConnectUntrusted(&h) != STATUS_SUCCESS) return E_FAIL;
    char name[] = "Negotiate"; LSA_STRING s{(USHORT)strlen(name), (USHORT)(strlen(name) + 1), name};
    NTSTATUS st = LsaLookupAuthenticationPackage(h, &s, pkg); LsaDeregisterLogonProcess(h);
    return st == STATUS_SUCCESS ? S_OK : E_FAIL;
}

class CProvider;

// =============================================================================================
class CCredential final : public ICredentialProviderCredential {
public:
    enum State { S_IDLE = 0, S_SCANNING, S_SUCCESS, S_FAILED, S_CONSUMED };

    CCredential(CProvider* prov, CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, const fl::UserEntry& u)
        : m_ref(1), m_prov(prov), m_cpus(cpus), m_user(u), m_events(nullptr), m_state(S_IDLE), m_gen(0),
          m_cancel(false), m_proc(nullptr), m_status(L"Look at the camera to sign in") { g_dllRefs++; }
    ~CCredential() { if (m_events) m_events->Release(); g_dllRefs--; }

    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    IFACEMETHODIMP_(ULONG) Release() { ULONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        static const QITAB qit[] = {QITABENT(CCredential, ICredentialProviderCredential), {0}};
        return QISearch(this, qit, riid, ppv);
    }

    IFACEMETHODIMP Advise(ICredentialProviderCredentialEvents* e) {
        std::lock_guard<std::mutex> g(m_mu);
        if (m_events) m_events->Release();
        m_events = e; if (e) e->AddRef(); return S_OK;
    }
    IFACEMETHODIMP UnAdvise() {
        std::lock_guard<std::mutex> g(m_mu);
        if (m_events) { m_events->Release(); m_events = nullptr; } return S_OK;
    }
    IFACEMETHODIMP SetSelected(BOOL* pbAutoLogon) {
        FL_TRY
        *pbAutoLogon = ReadyToSubmit() ? TRUE : FALSE;
        if (m_state == S_SUCCESS && !ReadyToSubmit()) m_state = S_IDLE;   // expired
        if (m_state == S_IDLE || m_state == S_FAILED) { if (m_state == S_FAILED) m_state = S_IDLE; StartScan(); }
        return S_OK;
        FL_CATCH
    }
    IFACEMETHODIMP SetDeselected() {
        FL_TRY CancelScan(); return S_OK; FL_CATCH       // choosing PIN/password releases the camera at once
    }
    IFACEMETHODIMP GetFieldState(DWORD id, CREDENTIAL_PROVIDER_FIELD_STATE* s, CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE* is) {
        if (id >= FID_COUNT) return E_INVALIDARG;
        *s = CPFS_DISPLAY_IN_SELECTED_TILE; *is = CPFIS_NONE;
        if (id == FID_IMAGE || id == FID_TITLE) *s = CPFS_DISPLAY_IN_BOTH;
        if (id == FID_RETRY && (m_state != S_FAILED || !m_retryOk)) *s = CPFS_HIDDEN;
        return S_OK;
    }
    IFACEMETHODIMP GetStringValue(DWORD id, PWSTR* out) {
        FL_TRY
        switch (id) {
        case FID_TITLE: { std::wstring t = L"Face Unlock - " + m_user.user; return SHStrDupW(t.c_str(), out); }
        case FID_STATUS: { std::lock_guard<std::mutex> g(m_mu); return SHStrDupW(m_status.c_str(), out); }
        case FID_RETRY: return SHStrDupW(L"Try face unlock again", out);
        }
        return E_INVALIDARG;
        FL_CATCH
    }
    IFACEMETHODIMP GetBitmapValue(DWORD id, HBITMAP* out) {
        if (id != FID_IMAGE) return E_INVALIDARG;
        *out = MakeTileBitmap(); return *out ? S_OK : E_OUTOFMEMORY;
    }
    IFACEMETHODIMP GetCheckboxValue(DWORD, BOOL*, PWSTR*) { return E_NOTIMPL; }
    IFACEMETHODIMP GetSubmitButtonValue(DWORD id, DWORD* adj) { if (id != FID_SUBMIT) return E_INVALIDARG; *adj = FID_STATUS; return S_OK; }
    IFACEMETHODIMP GetComboBoxValueCount(DWORD, DWORD*, DWORD*) { return E_NOTIMPL; }
    IFACEMETHODIMP GetComboBoxValueAt(DWORD, DWORD, PWSTR*) { return E_NOTIMPL; }
    IFACEMETHODIMP SetStringValue(DWORD, PCWSTR) { return E_NOTIMPL; }
    IFACEMETHODIMP SetCheckboxValue(DWORD, BOOL) { return E_NOTIMPL; }
    IFACEMETHODIMP SetComboBoxSelectedValue(DWORD, DWORD) { return E_NOTIMPL; }
    IFACEMETHODIMP CommandLinkClicked(DWORD id) {
        FL_TRY
        if (id == FID_RETRY && m_state == S_FAILED) { m_state = S_IDLE; StartScan(); }
        return S_OK;
        FL_CATCH
    }

    IFACEMETHODIMP GetSerialization(CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE* pcpgsr, CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* pcpcs,
                                    PWSTR* ppwszStatus, CREDENTIAL_PROVIDER_STATUS_ICON* pIcon) {
        FL_TRY
        *ppwszStatus = nullptr; *pIcon = CPSI_NONE;
        int expected = S_SUCCESS;
        bool fresh = ReadyToSubmit();
        if (!fresh || !m_state.compare_exchange_strong(expected, S_CONSUMED)) {
            if (!fresh && m_state == S_SUCCESS) m_state = S_IDLE;      // only a verified scan may sign in, once
            if (m_state == S_IDLE || m_state == S_FAILED) { m_state = S_IDLE; StartScan(); }
            *pcpgsr = CPGSR_NO_CREDENTIAL_NOT_FINISHED; return S_OK;
        }
        std::wstring pass; BYTE* buf = nullptr; DWORD cb = 0; ULONG pkg = 0;
        if (!fl::LoadCredential(m_user.sid, pass)) {
            m_state = S_FAILED; m_retryOk = false;
            SetStatus(L"Saved credential unavailable. Open FaceLock and register your face again.");
            fl::Log("serialize: credential unavailable");
            *pcpgsr = CPGSR_NO_CREDENTIAL_NOT_FINISHED; return S_OK;
        }
        HRESULT hr = PackLogon(m_cpus, m_user.domain, m_user.user, pass, &buf, &cb);
        SecureZeroMemory(&pass[0], pass.size() * sizeof(wchar_t));
        if (SUCCEEDED(hr)) hr = NegotiatePackage(&pkg);
        if (FAILED(hr)) { if (buf) { SecureZeroMemory(buf, cb); CoTaskMemFree(buf); } m_state = S_IDLE; return hr; }
        pcpcs->clsidCredentialProvider = CLSID_FaceLockProvider;
        pcpcs->rgbSerialization = buf; pcpcs->cbSerialization = cb; pcpcs->ulAuthenticationPackage = pkg;
        *pcpgsr = CPGSR_RETURN_CREDENTIAL_FINISHED;
        return S_OK;
        FL_CATCH
    }

    IFACEMETHODIMP ReportResult(NTSTATUS ntsStatus, NTSTATUS, PWSTR* ppwszStatus, CREDENTIAL_PROVIDER_STATUS_ICON* pIcon) {
        *ppwszStatus = nullptr; *pIcon = CPSI_NONE;
        m_state = S_IDLE;
        if (ntsStatus != STATUS_SUCCESS) {
            fl::Log("windows rejected the saved credential");
            SHStrDupW(L"Windows did not accept the saved password (was it changed?). Sign in with your PIN or password, then register your face again in FaceLock.", ppwszStatus);
            *pIcon = CPSI_ERROR;
        }
        return S_OK;
    }

    // A verified scan is only good for a few seconds, so a stale success can never auto-submit later.
    bool ReadyToSubmit() const { return m_state == S_SUCCESS && GetTickCount64() - m_successTick < 10000; }
    const std::wstring& Sid() const { return m_user.sid; }

private:
    template <class F> void WithEvents(F f) {              // never call LogonUI while holding our lock
        ICredentialProviderCredentialEvents* e = nullptr;
        { std::lock_guard<std::mutex> g(m_mu); e = m_events; if (e) e->AddRef(); }
        if (e) { try { f(e); } catch (...) {} e->Release(); }
    }
    void SetStatus(const std::wstring& text) {
        { std::lock_guard<std::mutex> g(m_mu); if (m_status == text) return; m_status = text; }
        WithEvents([&](ICredentialProviderCredentialEvents* e) { e->SetFieldString(this, FID_STATUS, text.c_str()); });
    }
    void ShowRetry(bool show) {
        m_retryOk = show;
        WithEvents([&](ICredentialProviderCredentialEvents* e) { e->SetFieldState(this, FID_RETRY, show ? CPFS_DISPLAY_IN_SELECTED_TILE : CPFS_HIDDEN); });
    }
    void StartScan();
    void RunScan(long gen);
    void CancelScan() {
        m_cancel = true; m_gen++;                          // invalidate any running worker
        { std::lock_guard<std::mutex> g(m_mu); if (m_proc) TerminateProcess(m_proc, 1); }
        int s = m_state; if (s == S_SCANNING || s == S_FAILED) m_state = S_IDLE;
    }

    LONG m_ref;
    CProvider* m_prov;
    CREDENTIAL_PROVIDER_USAGE_SCENARIO m_cpus;
    fl::UserEntry m_user;
    ICredentialProviderCredentialEvents* m_events;
    std::atomic<int> m_state;
    std::atomic<long> m_gen;
    std::atomic<bool> m_cancel, m_retryOk{false};
    std::atomic<ULONGLONG> m_successTick{0};
    HANDLE m_proc;
    std::wstring m_status;
    std::mutex m_mu;
};

// =============================================================================================
class CProvider final : public ICredentialProvider {
public:
    CProvider() : m_ref(1), m_events(nullptr), m_ctx(0) { g_dllRefs++; }
    ~CProvider() { for (auto* c : m_creds) c->Release(); if (m_events) m_events->Release(); g_dllRefs--; }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    IFACEMETHODIMP_(ULONG) Release() { ULONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        static const QITAB qit[] = {QITABENT(CProvider, ICredentialProvider), {0}}; return QISearch(this, qit, riid, ppv);
    }

    IFACEMETHODIMP SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO cpus, DWORD) {
        FL_TRY
        if (cpus != CPUS_LOGON && cpus != CPUS_UNLOCK_WORKSTATION) return E_NOTIMPL;
        if (GetSystemMetrics(SM_REMOTESESSION)) return E_NOTIMPL;      // no local camera in an RDP session
        if (!fl::IsEnabled()) return E_NOTIMPL;                        // "Disable Face Sign-in" in the app
        for (auto* c : m_creds) c->Release();
        m_creds.clear();

        std::wstring locked;                                           // when unlocking, only offer the locked user
        if (cpus == CPUS_UNLOCK_WORKSTATION) {
            LPWSTR name = nullptr; DWORD n = 0;
            if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSUserName, &name, &n) && name) { locked = name; WTSFreeMemory(name); }
        }
        for (auto& u : fl::LoadUsers()) {
            if (!locked.empty() && _wcsicmp(u.user.c_str(), locked.c_str()) != 0) continue;
            if (!fl::IsEnrolled(u.sid)) continue;
            if (auto* c = new (std::nothrow) CCredential(this, cpus, u)) m_creds.push_back(c);
        }
        return S_OK;
        FL_CATCH
    }
    IFACEMETHODIMP SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION*) { return E_NOTIMPL; }
    IFACEMETHODIMP Advise(ICredentialProviderEvents* e, UINT_PTR ctx) {
        std::lock_guard<std::mutex> g(m_mu);
        if (m_events) m_events->Release();
        m_events = e; m_ctx = ctx; if (e) e->AddRef(); return S_OK;
    }
    IFACEMETHODIMP UnAdvise() {
        std::lock_guard<std::mutex> g(m_mu);
        if (m_events) { m_events->Release(); m_events = nullptr; } return S_OK;
    }
    IFACEMETHODIMP GetFieldDescriptorCount(DWORD* n) { *n = FID_COUNT; return S_OK; }
    IFACEMETHODIMP GetFieldDescriptorAt(DWORD i, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR** pp) {
        if (i >= FID_COUNT) return E_INVALIDARG;
        auto* d = (CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR*)CoTaskMemAlloc(sizeof(CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR));
        if (!d) return E_OUTOFMEMORY;
        *d = kFields[i];
        HRESULT hr = SHStrDupW(kFields[i].pszLabel, &d->pszLabel);
        if (FAILED(hr)) { CoTaskMemFree(d); return hr; }
        *pp = d; return S_OK;
    }
    IFACEMETHODIMP GetCredentialCount(DWORD* count, DWORD* def, BOOL* autoLogon) {
        *count = (DWORD)m_creds.size();
        *def = m_creds.empty() ? CREDENTIAL_PROVIDER_NO_DEFAULT : 0;   // our tile is preselected => scan starts by itself
        *autoLogon = FALSE;
        for (DWORD i = 0; i < m_creds.size(); i++) if (m_creds[i]->ReadyToSubmit()) { *def = i; *autoLogon = TRUE; }
        return S_OK;
    }
    IFACEMETHODIMP GetCredentialAt(DWORD i, ICredentialProviderCredential** pp) {
        if (i >= m_creds.size()) return E_INVALIDARG;
        m_creds[i]->AddRef(); *pp = m_creds[i]; return S_OK;
    }
    void NotifyChanged() {
        ICredentialProviderEvents* e = nullptr; UINT_PTR ctx = 0;
        { std::lock_guard<std::mutex> g(m_mu); e = m_events; ctx = m_ctx; if (e) e->AddRef(); }
        if (e) { try { e->CredentialsChanged(ctx); } catch (...) {} e->Release(); }
    }

private:
    LONG m_ref;
    std::vector<CCredential*> m_creds;
    ICredentialProviderEvents* m_events;
    UINT_PTR m_ctx;
    std::mutex m_mu;
};

// ---- scan implementation ----
void CCredential::StartScan() {
    long gen;
    { std::lock_guard<std::mutex> g(m_mu);
      if (m_state == S_SCANNING || m_state == S_SUCCESS || m_state == S_CONSUMED) return;
      m_state = S_SCANNING; m_cancel = false; gen = ++m_gen; m_retryOk = false; }
    ShowRetry(false);
    SetStatus(L"Looking for you...");
    AddRef(); m_prov->AddRef(); g_dllRefs++;   // alive until the worker ends
    try {
        std::thread([this, gen] {
            try { RunScan(gen); } catch (...) { if (m_gen == gen) { m_state = S_FAILED; } }
            CProvider* p = m_prov; Release(); p->Release(); g_dllRefs--;   // DLL reference dropped last
        }).detach();
    } catch (...) { CProvider* p = m_prov; m_state = S_IDLE; Release(); p->Release(); g_dllRefs--; }
}

void CCredential::RunScan(long gen) {
    std::wstring exe = ModuleDir() + L"\\FaceLockAuth.exe";
    std::wstring cmd = L"\"" + exe + L"\" --authenticate --sid " + m_user.sid;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE}; HANDLE rd = nullptr, wr = nullptr;
    DWORD code = 2; std::string pending;
    if (CreatePipe(&rd, &wr, &sa, 0)) {
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.lpDesktop = (LPWSTR)L"winsta0\\winlogon";
        si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = INVALID_HANDLE_VALUE;
        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(wr);
        if (ok) {
            { std::lock_guard<std::mutex> g(m_mu); m_proc = pi.hProcess; }
            auto pump = [&] {
                DWORD avail = 0;
                while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
                    char buf[256]; DWORD got = 0;
                    if (!ReadFile(rd, buf, (DWORD)std::min<size_t>(sizeof buf, avail), &got, nullptr) || !got) break;
                    pending.append(buf, got);
                    size_t nl;
                    while ((nl = pending.find('\n')) != std::string::npos) {
                        std::string line = pending.substr(0, nl); pending.erase(0, nl + 1);
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (line.rfind("STATUS ", 0) == 0 && m_gen == gen) SetStatus(Widen(line.substr(7)));
                    }
                    if (pending.size() > 4096) pending.clear();
                }
            };
            for (int i = 0; i < 800 && m_gen == gen; i++) {                // 40 s absolute ceiling
                if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) break;
                pump();
            }
            pump();
            if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 2000);
            GetExitCodeProcess(pi.hProcess, &code);
            { std::lock_guard<std::mutex> g(m_mu); m_proc = nullptr; }
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        } else fl::Log("provider: could not start FaceLockAuth.exe");
        CloseHandle(rd);
    }
    if (m_gen != gen) return;                                              // cancelled or superseded: report nothing

    if (code == 0) {
        int exp = S_SCANNING;
        m_successTick = GetTickCount64();
        if (!m_state.compare_exchange_strong(exp, S_SUCCESS)) return;
        SetStatus(L"Recognized. Signing in...");
        m_prov->NotifyChanged();                                           // LogonUI re-queries => auto-submit
        return;
    }
    const wchar_t* msg = L"Face not recognized. Use your PIN or password, or try again.";
    bool retry = true;
    switch (code) {
    case 2: msg = L"Camera unavailable. Use your PIN or password."; break;
    case 3: msg = L"Face unlock is paused after failed attempts. Use your PIN or password."; retry = false; break;
    case 4: msg = L"Liveness check not passed. Use your PIN or password, or try again."; break;
    case 5: msg = L"No face detected. Use your PIN or password, or try again."; break;
    }
    int exp = S_SCANNING; m_state.compare_exchange_strong(exp, S_FAILED);
    SetStatus(msg);
    ShowRetry(retry);
}

// =============================================================================================
class CFactory final : public IClassFactory {
public:
    CFactory() : m_ref(1) {}
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    IFACEMETHODIMP_(ULONG) Release() { ULONG r = InterlockedDecrement(&m_ref); if (!r) delete this; return r; }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        static const QITAB qit[] = {QITABENT(CFactory, IClassFactory), {0}}; return QISearch(this, qit, riid, ppv);
    }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) {
        if (outer) return CLASS_E_NOAGGREGATION;
        auto* p = new (std::nothrow) CProvider(); if (!p) return E_OUTOFMEMORY;
        HRESULT hr = p->QueryInterface(riid, ppv); p->Release(); return hr;
    }
    IFACEMETHODIMP LockServer(BOOL lock) { if (lock) g_dllRefs++; else g_dllRefs--; return S_OK; }
private:
    LONG m_ref;
};

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!IsEqualCLSID(rclsid, CLSID_FaceLockProvider)) return CLASS_E_CLASSNOTAVAILABLE;
    auto* f = new (std::nothrow) CFactory(); if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(riid, ppv); f->Release(); return hr;
}
STDAPI DllCanUnloadNow() { return g_dllRefs.load() == 0 ? S_OK : S_FALSE; }

static HRESULT SetReg(const std::wstring& key, const wchar_t* name, const wchar_t* val) {
    LSTATUS r = RegSetKeyValueW(HKEY_LOCAL_MACHINE, key.c_str(), name, REG_SZ, val, (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    return r == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(r);
}
STDAPI DllRegisterServer() {
    wchar_t path[MAX_PATH]; GetModuleFileNameW(g_inst, path, MAX_PATH);
    std::wstring clsid = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kClsidStr;
    HRESULT hr = SetReg(clsid, nullptr, L"FaceLock Credential Provider");
    if (SUCCEEDED(hr)) hr = SetReg(clsid + L"\\InprocServer32", nullptr, path);
    if (SUCCEEDED(hr)) hr = SetReg(clsid + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    if (SUCCEEDED(hr)) hr = SetReg(std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\") + kClsidStr, nullptr, L"FaceLock");
    return hr;
}
STDAPI DllUnregisterServer() {
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kClsidStr).c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\") + kClsidStr).c_str());
    return S_OK;
}
BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) { g_inst = h; DisableThreadLibraryCalls(h); }
    return TRUE;
}
