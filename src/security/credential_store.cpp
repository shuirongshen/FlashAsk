#include "security/credential_store.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincred.h>

#include <cstring>

namespace flashask::security {

namespace {
constexpr const wchar_t* kTargetName = L"FlashAsk/DeepSeekApiKey";
constexpr const wchar_t* kUserName = L"deepseek-api";
}  // namespace

bool CredentialStore::SaveApiKey(const std::string& api_key) {
    if (api_key.empty()) {
        return DeleteApiKey();
    }

    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(kTargetName);
    cred.UserName = const_cast<LPWSTR>(kUserName);
    cred.CredentialBlobSize = static_cast<DWORD>(api_key.size());
    cred.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(api_key.data()));
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;

    return CredWriteW(&cred, 0) != FALSE;
}

std::string CredentialStore::LoadApiKey() {
    PCREDENTIALW pcred = nullptr;
    if (!CredReadW(kTargetName, CRED_TYPE_GENERIC, 0, &pcred) || !pcred) {
        return {};
    }
    std::string key;
    if (pcred->CredentialBlob && pcred->CredentialBlobSize > 0) {
        key.assign(reinterpret_cast<const char*>(pcred->CredentialBlob), pcred->CredentialBlobSize);
        SecureZeroMemory(pcred->CredentialBlob, pcred->CredentialBlobSize);
    }
    CredFree(pcred);
    return key;
}

bool CredentialStore::DeleteApiKey() {
    if (CredDeleteW(kTargetName, CRED_TYPE_GENERIC, 0)) {
        return true;
    }
    return GetLastError() == ERROR_NOT_FOUND;
}

bool CredentialStore::HasApiKey() {
    std::string key = LoadApiKey();
    bool has = !key.empty();
    if (!key.empty()) {
        SecureZeroMemory(key.data(), key.size());
    }
    return has;
}

std::string CredentialStore::MaskKeyForDisplay(const std::string& api_key) {
    if (api_key.empty()) return {};
    if (api_key.size() <= 8) return "••••••••";
    return api_key.substr(0, 4) + "••••••••" + api_key.substr(api_key.size() - 4);
}

}  // namespace flashask::security

#else
// Non-Windows stub for host-side unit testing only (never writes plaintext to disk)
namespace flashask::security {
namespace {
std::string& InMemoryKey() {
    static std::string key;
    return key;
}
}  // namespace
bool CredentialStore::SaveApiKey(const std::string& api_key) {
    InMemoryKey() = api_key;
    return true;
}
std::string CredentialStore::LoadApiKey() { return InMemoryKey(); }
bool CredentialStore::DeleteApiKey() {
    InMemoryKey().clear();
    return true;
}
bool CredentialStore::HasApiKey() { return !InMemoryKey().empty(); }
std::string CredentialStore::MaskKeyForDisplay(const std::string& api_key) {
    if (api_key.empty()) return {};
    if (api_key.size() <= 8) return "••••••••";
    return api_key.substr(0, 4) + "••••••••" + api_key.substr(api_key.size() - 4);
}
}  // namespace flashask::security
#endif
