// Credential protection using Windows CNG.
//
//   password --AES-256-GCM(random key, AAD = SID)--> ciphertext
//   random AES key --RSA-OAEP--> wrapped with a NON-EXPORTABLE machine key
//                                (TPM-backed "Microsoft Platform Crypto Provider" when a TPM exists,
//                                 otherwise the "Microsoft Software Key Storage Provider")
//   blob (base64) is then kept in an LSA secret (readable only by SYSTEM).
//
// The plaintext password therefore never touches disk, the LSA store only ever holds ciphertext, and
// the key that decrypts it cannot be exported from the machine.
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <wincrypt.h>
#include <string>
#include <vector>

namespace fl {

// The self-test swaps this for a throw-away key so it can never touch a real installation's key.
inline const wchar_t*& KeyNameRef() { static const wchar_t* n = L"FaceLock-Credential-Key-v1"; return n; }
inline const wchar_t* KeyName() { return KeyNameRef(); }

struct KeyHandles {
    NCRYPT_PROV_HANDLE prov = 0; NCRYPT_KEY_HANDLE key = 0; bool tpm = false;
    ~KeyHandles() { if (key) NCryptFreeObject(key); if (prov) NCryptFreeObject(prov); }
};

// Opens the machine key; creates it (non-exportable) when `create` is set and it does not exist yet.
inline bool OpenCredentialKey(KeyHandles& h, bool create) {
    const wchar_t* providers[] = {MS_PLATFORM_CRYPTO_PROVIDER, MS_KEY_STORAGE_PROVIDER};
    for (int pass = 0; pass < (create ? 2 : 1); pass++) {        // pass 0: look for an existing key
        for (const wchar_t* pn : providers) {
            NCRYPT_PROV_HANDLE prov = 0;
            if (NCryptOpenStorageProvider(&prov, pn, 0) != ERROR_SUCCESS) continue;
            NCRYPT_KEY_HANDLE key = 0;
            if (pass == 0) {
                if (NCryptOpenKey(prov, &key, KeyName(), 0, NCRYPT_MACHINE_KEY_FLAG) == ERROR_SUCCESS) {
                    h.prov = prov; h.key = key; h.tpm = (pn == providers[0]); return true;
                }
            } else {
                if (NCryptCreatePersistedKey(prov, &key, BCRYPT_RSA_ALGORITHM, KeyName(), 0,
                                             NCRYPT_MACHINE_KEY_FLAG | NCRYPT_OVERWRITE_KEY_FLAG) == ERROR_SUCCESS) {
                    DWORD bits = 2048, policy = 0;               // policy 0 = not exportable, not archivable
                    NCryptSetProperty(key, NCRYPT_LENGTH_PROPERTY, (PBYTE)&bits, sizeof bits, NCRYPT_PERSIST_FLAG);
                    NCryptSetProperty(key, NCRYPT_EXPORT_POLICY_PROPERTY, (PBYTE)&policy, sizeof policy, NCRYPT_PERSIST_FLAG);
                    if (NCryptFinalizeKey(key, 0) == ERROR_SUCCESS) {
                        h.prov = prov; h.key = key; h.tpm = (pn == providers[0]); return true;
                    }
                    NCryptFreeObject(key);
                }
            }
            NCryptFreeObject(prov);
        }
    }
    return false;
}

inline void DeleteCredentialKey() {
    const wchar_t* providers[] = {MS_PLATFORM_CRYPTO_PROVIDER, MS_KEY_STORAGE_PROVIDER};
    for (const wchar_t* pn : providers) {
        NCRYPT_PROV_HANDLE prov = 0; NCRYPT_KEY_HANDLE key = 0;
        if (NCryptOpenStorageProvider(&prov, pn, 0) != ERROR_SUCCESS) continue;
        if (NCryptOpenKey(prov, &key, KeyName(), 0, NCRYPT_MACHINE_KEY_FLAG) == ERROR_SUCCESS)
            NCryptDeleteKey(key, 0);                              // also frees the handle
        NCryptFreeObject(prov);
    }
}

inline void PutU16(std::vector<BYTE>& v, size_t x) { v.push_back((BYTE)(x & 0xFF)); v.push_back((BYTE)(x >> 8)); }
inline bool GetU16(const std::vector<BYTE>& v, size_t& pos, size_t& out) {
    if (pos + 2 > v.size()) return false;
    out = v[pos] | (v[pos + 1] << 8); pos += 2;
    return true;
}

inline bool B64Encode(const std::vector<BYTE>& in, std::wstring& out) {
    DWORD n = 0;
    if (!CryptBinaryToStringW(in.data(), (DWORD)in.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &n)) return false;
    out.assign(n, L'\0');
    if (!CryptBinaryToStringW(in.data(), (DWORD)in.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, &out[0], &n)) return false;
    out.resize(n); return true;
}
inline bool B64Decode(const std::wstring& in, std::vector<BYTE>& out) {
    DWORD n = 0;
    if (!CryptStringToBinaryW(in.c_str(), (DWORD)in.size(), CRYPT_STRING_BASE64, nullptr, &n, nullptr, nullptr)) return false;
    out.resize(n);
    if (!CryptStringToBinaryW(in.c_str(), (DWORD)in.size(), CRYPT_STRING_BASE64, out.data(), &n, nullptr, nullptr)) return false;
    out.resize(n); return true;
}

struct AesGcm {
    BCRYPT_ALG_HANDLE alg = nullptr; BCRYPT_KEY_HANDLE key = nullptr;
    bool Init(const BYTE* k, ULONG cb) {
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return false;
        if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof(BCRYPT_CHAIN_MODE_GCM), 0) != 0) return false;
        return BCryptGenerateSymmetricKey(alg, &key, nullptr, 0, (PUCHAR)k, cb, 0) == 0;
    }
    ~AesGcm() { if (key) BCryptDestroyKey(key); if (alg) BCryptCloseAlgorithmProvider(alg, 0); }
};

// Returns base64 blob suitable for an LSA secret.
inline bool SealPassword(const std::wstring& sid, const std::wstring& password, std::wstring& blobB64) {
    KeyHandles kh; if (!OpenCredentialKey(kh, true)) return false;
    BYTE aesKey[32], nonce[12], tag[16];
    if (BCryptGenRandom(nullptr, aesKey, sizeof aesKey, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 ||
        BCryptGenRandom(nullptr, nonce, sizeof nonce, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return false;

    std::vector<BYTE> pt((BYTE*)password.data(), (BYTE*)password.data() + password.size() * sizeof(wchar_t)), ct(pt.size());
    bool ok = false; std::vector<BYTE> blob;
    {
        AesGcm g;
        if (g.Init(aesKey, sizeof aesKey)) {
            BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ai; BCRYPT_INIT_AUTH_MODE_INFO(ai);
            ai.pbNonce = nonce; ai.cbNonce = sizeof nonce; ai.pbTag = tag; ai.cbTag = sizeof tag;
            ai.pbAuthData = (PUCHAR)sid.data(); ai.cbAuthData = (ULONG)(sid.size() * sizeof(wchar_t));
            ULONG done = 0;
            ok = BCryptEncrypt(g.key, pt.data(), (ULONG)pt.size(), &ai, nullptr, 0, ct.data(), (ULONG)ct.size(), &done, 0) == 0;
        }
    }
    SecureZeroMemory(pt.data(), pt.size());
    if (ok) {                                                   // wrap the AES key with the machine key
        BCRYPT_OAEP_PADDING_INFO oaep{BCRYPT_SHA1_ALGORITHM, nullptr, 0};   // SHA-1 OAEP is accepted by every TPM
        DWORD cb = 0;
        ok = NCryptEncrypt(kh.key, aesKey, sizeof aesKey, &oaep, nullptr, 0, &cb, NCRYPT_PAD_OAEP_FLAG) == ERROR_SUCCESS;
        std::vector<BYTE> wrapped(cb);
        if (ok) ok = NCryptEncrypt(kh.key, aesKey, sizeof aesKey, &oaep, wrapped.data(), cb, &cb, NCRYPT_PAD_OAEP_FLAG) == ERROR_SUCCESS;
        if (ok) {
            wrapped.resize(cb);
            blob = {'F', 'L', 'C', '2'};
            PutU16(blob, wrapped.size()); blob.insert(blob.end(), wrapped.begin(), wrapped.end());
            blob.insert(blob.end(), nonce, nonce + sizeof nonce); blob.insert(blob.end(), tag, tag + sizeof tag);
            PutU16(blob, ct.size()); blob.insert(blob.end(), ct.begin(), ct.end());
        }
    }
    SecureZeroMemory(aesKey, sizeof aesKey);
    return ok && B64Encode(blob, blobB64);
}

inline bool UnsealPassword(const std::wstring& sid, const std::wstring& blobB64, std::wstring& password) {
    std::vector<BYTE> blob; if (!B64Decode(blobB64, blob) || blob.size() < 4 || memcmp(blob.data(), "FLC2", 4) != 0) return false;
    size_t pos = 4, wl = 0, cl = 0;
    if (!GetU16(blob, pos, wl) || pos + wl + 28 > blob.size()) return false;
    std::vector<BYTE> wrapped(blob.begin() + pos, blob.begin() + pos + wl); pos += wl;
    BYTE nonce[12], tag[16]; memcpy(nonce, &blob[pos], 12); pos += 12; memcpy(tag, &blob[pos], 16); pos += 16;
    if (!GetU16(blob, pos, cl) || pos + cl != blob.size() || cl % 2) return false;
    std::vector<BYTE> ct(blob.begin() + pos, blob.end());

    KeyHandles kh; if (!OpenCredentialKey(kh, false)) return false;
    BCRYPT_OAEP_PADDING_INFO oaep{BCRYPT_SHA1_ALGORITHM, nullptr, 0};
    BYTE aesKey[64]; DWORD ak = 0;
    if (NCryptDecrypt(kh.key, wrapped.data(), (DWORD)wrapped.size(), &oaep, aesKey, sizeof aesKey, &ak, NCRYPT_PAD_OAEP_FLAG) != ERROR_SUCCESS || ak != 32)
        { SecureZeroMemory(aesKey, sizeof aesKey); return false; }
    std::vector<BYTE> pt(ct.size()); bool ok = false;
    {
        AesGcm g;
        if (g.Init(aesKey, 32)) {
            BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ai; BCRYPT_INIT_AUTH_MODE_INFO(ai);
            ai.pbNonce = nonce; ai.cbNonce = sizeof nonce; ai.pbTag = tag; ai.cbTag = sizeof tag;
            ai.pbAuthData = (PUCHAR)sid.data(); ai.cbAuthData = (ULONG)(sid.size() * sizeof(wchar_t));   // blob is bound to the account
            ULONG done = 0;
            ok = BCryptDecrypt(g.key, ct.data(), (ULONG)ct.size(), &ai, nullptr, 0, pt.data(), (ULONG)pt.size(), &done, 0) == 0;
            pt.resize(done);
        }
    }
    SecureZeroMemory(aesKey, sizeof aesKey);
    if (ok) password.assign((wchar_t*)pt.data(), pt.size() / sizeof(wchar_t));
    SecureZeroMemory(pt.data(), pt.size());
    return ok;
}

}  // namespace fl
