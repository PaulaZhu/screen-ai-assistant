#include "json_util.h"

#include <cctype>

namespace {

bool is_json_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

void encode_utf8(unsigned int code, std::string& out) {
    if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

bool parse_hex4(const std::string& s, size_t pos, unsigned int& out) {
    if (pos + 4 > s.size()) return false;
    out = 0;
    for (int k = 0; k < 4; ++k) {
        char c = s[pos + k];
        unsigned int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        out = (out << 4) | d;
    }
    return true;
}

// Locate the opening quote of a string value for `"key"` after `from`.
// Returns string::npos if not found. On success, returns the index of the
// character immediately after the opening `"`.
size_t find_value_start(const std::string& text, const std::string& key, size_t from) {
    std::string needle = "\"" + key + "\"";
    size_t pos = from;
    while (pos < text.size()) {
        size_t hit = text.find(needle, pos);
        if (hit == std::string::npos) return std::string::npos;

        size_t after = hit + needle.size();
        while (after < text.size() && is_json_space(text[after])) ++after;
        if (after >= text.size() || text[after] != ':') {
            pos = hit + 1;
            continue;
        }
        ++after;
        while (after < text.size() && is_json_space(text[after])) ++after;
        if (after >= text.size() || text[after] != '"') {
            // Not a string value — could be number, object, etc. Skip.
            pos = hit + 1;
            continue;
        }
        return after + 1;
    }
    return std::string::npos;
}

}  // namespace

namespace json_util {

bool extract_string(const std::string& text,
                    const std::string& key,
                    std::string& out,
                    size_t search_from,
                    size_t* out_consumed) {
    out.clear();
    size_t value_start = find_value_start(text, key, search_from);
    if (value_start == std::string::npos) {
        if (out_consumed) *out_consumed = text.size();
        return false;
    }

    size_t i = value_start;
    while (i < text.size()) {
        char c = text[i];
        if (c == '"') {
            if (out_consumed) *out_consumed = i + 1;
            return true;
        }
        if (c != '\\') {
            out += c;
            ++i;
            continue;
        }
        if (i + 1 >= text.size()) {
            // Trailing backslash — truncated.
            if (out_consumed) *out_consumed = i;
            return false;
        }
        char esc = text[i + 1];
        switch (esc) {
            case '"':  out += '"';  i += 2; break;
            case '\\': out += '\\'; i += 2; break;
            case '/':  out += '/';  i += 2; break;
            case 'b':  out += '\b'; i += 2; break;
            case 'f':  out += '\f'; i += 2; break;
            case 'n':  out += '\n'; i += 2; break;
            case 'r':  out += '\r'; i += 2; break;
            case 't':  out += '\t'; i += 2; break;
            case 'u': {
                unsigned int code;
                if (!parse_hex4(text, i + 2, code)) {
                    // Truncated \uXXXX.
                    if (out_consumed) *out_consumed = i;
                    return false;
                }
                if (code >= 0xD800 && code <= 0xDBFF) {
                    // High surrogate; need a following low surrogate.
                    if (i + 12 > text.size() ||
                        text[i + 6] != '\\' || text[i + 7] != 'u') {
                        if (out_consumed) *out_consumed = i;
                        return false;
                    }
                    unsigned int low;
                    if (!parse_hex4(text, i + 8, low)) {
                        if (out_consumed) *out_consumed = i;
                        return false;
                    }
                    if (low < 0xDC00 || low > 0xDFFF) {
                        // Malformed pair — emit replacement char and move on.
                        encode_utf8(0xFFFD, out);
                        i += 6;
                        break;
                    }
                    unsigned int full = 0x10000 + (((code - 0xD800) << 10) | (low - 0xDC00));
                    encode_utf8(full, out);
                    i += 12;
                } else {
                    encode_utf8(code, out);
                    i += 6;
                }
                break;
            }
            default:
                // Unknown escape — keep the character literally.
                out += esc;
                i += 2;
                break;
        }
    }

    // Reached end of input without closing quote.
    if (out_consumed) *out_consumed = i;
    return false;
}

}  // namespace json_util
