#pragma once

#include <string>

namespace flashask::security {

// Securely stores, loads, and deletes the DeepSeek API Key using Windows Credential Manager.
// - Never writes plaintext to disk or logs.
// - Zeroes memory buffers after use.
class CredentialStore {
public:
    static bool SaveApiKey(const std::string& api_key);
    static std::string LoadApiKey();
    static bool DeleteApiKey();
    static bool HasApiKey();

    // Returns a masked representation (e.g. "sk-****abcd") safe for UI display.
    static std::string MaskKeyForDisplay(const std::string& api_key);
};

}  // namespace flashask::security
