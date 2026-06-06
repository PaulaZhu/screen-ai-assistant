#pragma once

#include <string>

namespace json_util {

// Find the JSON string value for a given key in `text`.
//
// `key` is the unquoted key name (e.g. "content"). Searches for the pattern
// `"key"` followed by `:` and a string literal, with optional whitespace
// between tokens. Returns the fully-decoded UTF-8 value (escape sequences
// resolved, including \uXXXX surrogate pairs).
//
// Returns true on success and writes the value to `out`. Returns false if
// the key is not present, or the value is not a string, or the value is
// truncated (no closing quote). On truncation, `out_consumed` (if non-null)
// is set to the byte index where parsing stopped, so callers can buffer
// unparsed trailing bytes for the next chunk.
bool extract_string(const std::string& text,
                    const std::string& key,
                    std::string& out,
                    size_t search_from = 0,
                    size_t* out_consumed = nullptr);

}
