#pragma once

#include <string>

namespace secure_storage {

// DPAPI-encrypt `plain` with the current user's key and return the
// ciphertext as a lowercase hex string. Returns empty on failure.
std::string encrypt_to_hex(const std::string& plain);

// Reverse of `encrypt_to_hex`. Returns empty on failure (e.g. the blob was
// created by a different user, or `hex` is malformed).
std::string decrypt_from_hex(const std::string& hex);

}
