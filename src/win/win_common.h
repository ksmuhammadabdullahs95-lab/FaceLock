// Windows storage layer: paths, ACLs, DPAPI-protected face templates, LSA secrets, enabled flag, log.
#pragma once
#ifndef WIN32_NO_STATUS
#define WIN32_NO_STATUS
#endif
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <ntsecapi.h>
#include <wincrypt.h>
#include <aclapi.h>
#include <sddl.h>
#include "../core/config.h"
#include "../core/lockout.h"
#include "../core/types.h"
#include "secure_store.h"
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fl {

// ---------- paths ----------
inline std::wstring DataDir() {
    wchar_t b[MAX_PATH]; DWORD n = GetEnvironmentVariableW(L"ProgramData", b, MAX_PATH);
    return (n && n < MAX_PATH) ? std::wstring(b) + L"\\FaceLock" : L"C:\\ProgramData\\FaceLock";
}
inline std::wstring TemplateDir() { return DataDir() + L"\\templates"; }
inline std::wstring TemplatePath(const std::wstring& sid) { return TemplateDir() + L"\\" + sid + L".dat"; }
inline std::wstring UsersFile()   { return DataDir() + L"\\users.txt"; }
inline std::wstring ConfigFile()  { return DataDir() + L"\\config.ini"; }
inline std::wstring LockoutFile() { return DataDir() + L"\\lockout.txt"; }
inline std::wstring LogFile()     { return DataDir() + L"\\facelock.log"; }
inline std::wstring SecretName(const std::wstring& sid) { return L"FaceLock_" + sid; }

inline bool ValidSid(const std::wstring& s) {
    if (s.size() < 5 || s.size() > 200 || s.rfind(L"S-", 0) != 0) return false;
    for (wchar_t c : s) if (!(iswalnum(c) || c == L'-')) return false;
    return true;
}

// Folder readable/writable only by SYSTEM and Administrators.
inline bool EnsureSecureDirs() {
    CreateDirectoryW(DataDir().c_str(), nullptr);
    CreateDirectoryW(TemplateDir().c_str(), nullptr);
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sd, nullptr)) return false;
    BOOL present = FALSE, def = FALSE; PACL dacl = nullptr;
    GetSecurityDescriptorDacl(sd, &present, &dacl, &def);
    std::wstring dir = DataDir();
    DWORD r = SetNamedSecurityInfoW(&dir[0], SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                    nullptr, nullptr, dacl, nullptr);
    LocalFree(sd);
    return r == ERROR_SUCCESS;
}

// ---------- file io (atomic writes) ----------
inline bool ReadAll(const std::wstring& p, std::vector<BYTE>& out) {
    std::ifstream f(std::filesystem::path(p), std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}
inline bool WriteAll(const std::wstring& p, const void* d, size_t n) {
    std::wstring tmp = p + L".tmp";
    {
        std::ofstream f(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write((const char*)d, (std::streamsize)n);
        if (!f) return false;
    }
    return MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

inline void Log(const std::string& line) {            // diagnostic events only: never images, never secrets
    std::error_code ec;
    if (std::filesystem::exists(LogFile(), ec) && std::filesystem::file_size(LogFile(), ec) > 64 * 1024)
        std::filesystem::rename(LogFile(), LogFile() + L".old", ec);
    time_t now = time(nullptr); tm t{}; localtime_s(&t, &now); char ts[32]; strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S ", &t);
    std::ofstream f(std::filesystem::path(LogFile()), std::ios::app);
    if (f) f << ts << line << "\n";
}

// ---------- DPAPI (machine scope; the folder ACL is the access control) ----------
inline bool Protect(const std::vector<BYTE>& in, std::vector<BYTE>& out) {
    static BYTE ent[] = "FaceLock.template.v2";
    DATA_BLOB i{(DWORD)in.size(), (BYTE*)in.data()}, e{(DWORD)sizeof(ent), ent}, o{};
    if (!CryptProtectData(&i, L"FaceLock", &e, nullptr, nullptr, CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &o)) return false;
    out.assign(o.pbData, o.pbData + o.cbData); LocalFree(o.pbData); return true;
}
inline bool Unprotect(const std::vector<BYTE>& in, std::vector<BYTE>& out) {
    static BYTE ent[] = "FaceLock.template.v2";
    DATA_BLOB i{(DWORD)in.size(), (BYTE*)in.data()}, e{(DWORD)sizeof(ent), ent}, o{};
    if (!CryptUnprotectData(&i, nullptr, &e, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &o)) return false;
    out.assign(o.pbData, o.pbData + o.cbData); LocalFree(o.pbData); return true;
}

// Template blob: 'FLT2' | uint32 count | uint32 dim | floats
inline bool SaveTemplates(const std::wstring& sid, const std::vector<Embedding>& v) {
    if (!ValidSid(sid) || v.empty() || v.size() > 200) return false;
    uint32_t count = (uint32_t)v.size(), dim = kDim;
    std::vector<BYTE> raw(12 + v.size() * kDim * 4);
    memcpy(raw.data(), "FLT2", 4); memcpy(raw.data() + 4, &count, 4); memcpy(raw.data() + 8, &dim, 4);
    for (size_t i = 0; i < v.size(); i++) memcpy(raw.data() + 12 + i * kDim * 4, v[i].data(), kDim * 4);
    std::vector<BYTE> enc; if (!Protect(raw, enc)) return false;
    return WriteAll(TemplatePath(sid), enc.data(), enc.size());
}
inline bool LoadTemplates(const std::wstring& sid, std::vector<Embedding>& out) {
    std::vector<BYTE> enc, raw;
    if (!ValidSid(sid) || !ReadAll(TemplatePath(sid), enc) || !Unprotect(enc, raw)) return false;
    if (raw.size() < 12 || memcmp(raw.data(), "FLT2", 4) != 0) return false;
    uint32_t count, dim; memcpy(&count, raw.data() + 4, 4); memcpy(&dim, raw.data() + 8, 4);
    if (dim != kDim || count == 0 || count > 200 || raw.size() != 12 + (size_t)count * dim * 4) return false;
    out.resize(count);
    for (uint32_t i = 0; i < count; i++) memcpy(out[i].data(), raw.data() + 12 + (size_t)i * kDim * 4, kDim * 4);
    return true;
}

// ---------- enrolled users: sid \t domain \t user (UTF-8) ----------
struct UserEntry { std::wstring sid, domain, user; };

inline std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr); return s;
}
inline std::wstring FromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w;
}
inline std::vector<UserEntry> LoadUsers() {
    std::vector<UserEntry> v; std::vector<BYTE> raw;
    if (!ReadAll(UsersFile(), raw)) return v;
    std::wstring all = FromUtf8(std::string(raw.begin(), raw.end())); size_t pos = 0;
    while (pos < all.size()) {
        size_t e = all.find(L'\n', pos); if (e == std::wstring::npos) e = all.size();
        std::wstring line = all.substr(pos, e - pos); pos = e + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t a = line.find(L'\t'); if (a == std::wstring::npos) continue;
        size_t b = line.find(L'\t', a + 1); if (b == std::wstring::npos) continue;
        UserEntry u{line.substr(0, a), line.substr(a + 1, b - a - 1), line.substr(b + 1)};
        if (ValidSid(u.sid) && !u.user.empty()) v.push_back(u);
    }
    return v;
}
inline bool SaveUsers(const std::vector<UserEntry>& v) {
    std::wstring all; for (auto& u : v) all += u.sid + L"\t" + u.domain + L"\t" + u.user + L"\n";
    std::string s = ToUtf8(all); return WriteAll(UsersFile(), s.data(), s.size());
}
inline bool IsEnrolled(const std::wstring& sid) {
    return GetFileAttributesW(TemplatePath(sid).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// ---------- LSA secrets: hold ONLY the CNG-sealed credential blob ----------
inline void InitLsaString(LSA_UNICODE_STRING& s, const std::wstring& w) {
    s.Buffer = const_cast<PWSTR>(w.c_str()); s.Length = (USHORT)(w.size() * sizeof(wchar_t)); s.MaximumLength = s.Length + sizeof(wchar_t);
}
inline bool LsaStoreSecret(const std::wstring& name, const std::wstring* value) {   // null value deletes
    LSA_OBJECT_ATTRIBUTES oa{}; LSA_HANDLE h = nullptr;
    if (LsaOpenPolicy(nullptr, &oa, POLICY_CREATE_SECRET, &h) != STATUS_SUCCESS) return false;
    LSA_UNICODE_STRING key, val; InitLsaString(key, name);
    NTSTATUS st;
    if (value) { InitLsaString(val, *value); st = LsaStorePrivateData(h, &key, &val); } else st = LsaStorePrivateData(h, &key, nullptr);
    LsaClose(h);
    return st == STATUS_SUCCESS || (!value);       // deleting a missing secret is fine
}
inline bool LsaReadSecret(const std::wstring& name, std::wstring& out) {
    LSA_OBJECT_ATTRIBUTES oa{}; LSA_HANDLE h = nullptr;
    if (LsaOpenPolicy(nullptr, &oa, POLICY_GET_PRIVATE_INFORMATION, &h) != STATUS_SUCCESS) return false;
    LSA_UNICODE_STRING key; InitLsaString(key, name);
    PLSA_UNICODE_STRING data = nullptr;
    NTSTATUS st = LsaRetrievePrivateData(h, &key, &data); LsaClose(h);
    if (st != STATUS_SUCCESS || !data) return false;
    out.assign(data->Buffer, data->Length / sizeof(wchar_t));
    SecureZeroMemory(data->Buffer, data->Length); LsaFreeMemory(data);
    return true;
}

inline bool StoreCredential(const std::wstring& sid, const std::wstring& password) {
    std::wstring blob; if (!SealPassword(sid, password, blob)) return false;
    return LsaStoreSecret(SecretName(sid), &blob);
}
inline bool LoadCredential(const std::wstring& sid, std::wstring& password) {
    std::wstring blob; if (!LsaReadSecret(SecretName(sid), blob)) return false;
    return UnsealPassword(sid, blob, password);
}

// ---------- settings ----------
inline Config LoadConfig() {
    std::vector<BYTE> raw; std::string text;
    if (ReadAll(ConfigFile(), raw)) text.assign(raw.begin(), raw.end());
    return ParseConfig(text);
}
inline bool IsEnabled() {                              // default ON until explicitly disabled
    DWORD v = 1, cb = sizeof v;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\FaceLock", L"Enabled", RRF_RT_REG_DWORD, nullptr, &v, &cb) != ERROR_SUCCESS) return true;
    return v != 0;
}
inline bool SetEnabled(bool on) {
    DWORD v = on ? 1 : 0;
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\FaceLock", L"Enabled", REG_DWORD, &v, sizeof v) == ERROR_SUCCESS;
}
inline LockoutState ReadLockout() {
    std::vector<BYTE> raw; if (!ReadAll(LockoutFile(), raw)) return LockoutState();
    return ParseLockout(std::string(raw.begin(), raw.end()));
}
inline void WriteLockout(const LockoutState& s) { std::string t = SerializeLockout(s); WriteAll(LockoutFile(), t.data(), t.size()); }

inline void RemoveUserData(const std::wstring& sid) {
    DeleteFileW(TemplatePath(sid).c_str());
    LsaStoreSecret(SecretName(sid), nullptr);
    std::vector<UserEntry> keep; for (auto& u : LoadUsers()) if (u.sid != sid) keep.push_back(u);
    SaveUsers(keep);
}

}  // namespace fl
