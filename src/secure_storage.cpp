#include "secure_storage.h"

#include <windows.h>
#include <wincrypt.h>
#include <vector>

#pragma comment(lib, "crypt32.lib")

namespace {

std::string bytes_to_hex(const BYTE* data, size_t len) {
    static const char hexdigit[] = "0123456789abcdef";
    std::string out;
    out.resize(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out[i * 2]     = hexdigit[(data[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hexdigit[data[i] & 0x0F];
    }
    return out;
}

bool hex_to_bytes(const std::string& hex, std::vector<BYTE>& out) {
    if (hex.size() % 2 != 0) return false;
    out.clear();
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        auto hex_digit = [](char c, BYTE& v) -> bool {
            if (c >= '0' && c <= '9') { v = c - '0'; return true; }
            if (c >= 'a' && c <= 'f') { v = c - 'a' + 10; return true; }
            if (c >= 'A' && c <= 'F') { v = c - 'A' + 10; return true; }
            return false;
        };
        BYTE hi, lo;
        if (!hex_digit(hex[i], hi) || !hex_digit(hex[i + 1], lo)) return false;
        out.push_back((hi << 4) | lo);
    }
    return true;
}

}  // namespace

namespace secure_storage {

std::string encrypt_to_hex(const std::string& plain) {
    if (plain.empty()) return "";

    DATA_BLOB in;
    in.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()));
    in.cbData = static_cast<DWORD>(plain.size());

    DATA_BLOB out = {};
    BOOL ok = CryptProtectData(
        &in,
        L"screen-ai-assistant api key",
        nullptr,
        nullptr,
        nullptr,
        CRYPTPROTECT_UI_FORBIDDEN,
        &out);
    if (!ok) return "";

    std::string hex = bytes_to_hex(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return hex;
}

std::string decrypt_from_hex(const std::string& hex) {
    if (hex.empty()) return "";

    std::vector<BYTE> bytes;
    if (!hex_to_bytes(hex, bytes) || bytes.empty()) return "";

    DATA_BLOB in;
    in.pbData = bytes.data();
    in.cbData = static_cast<DWORD>(bytes.size());

    DATA_BLOB out = {};
    BOOL ok = CryptUnprotectData(
        &in,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        CRYPTPROTECT_UI_FORBIDDEN,
        &out);
    if (!ok) return "";

    std::string plain(reinterpret_cast<char*>(out.pbData), out.cbData);
    LocalFree(out.pbData);
    return plain;
}

}  // namespace secure_storage
