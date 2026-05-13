#include "ai_client.h"
#include "screen_capture.h"

#include <windows.h>
#include <winhttp.h>
#include <iostream>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")

static void append_escaped_byte(std::string& out, unsigned char b)
{
    char buf[8];
    snprintf(buf, sizeof(buf), "\\u%04x", b);
    out += buf;
}

static std::string escape_json_string(const std::string& s)
{
    std::string result;
    result.reserve(s.size() * 3);

    size_t i = 0;
    while (i < s.size()) {
        unsigned char b = static_cast<unsigned char>(s[i]);

        if ((b & 0x80) == 0) {
            switch (b) {
                case '"':  result += "\\\""; break;
                case '\\': result += "\\\\"; break;
                case '\b': result += "\\b";  break;
                case '\f': result += "\\f";  break;
                case '\n': result += "\\n";  break;
                case '\r': result += "\\r";  break;
                case '\t': result += "\\t";  break;
                default:
                    if (b < 0x20) {
                        append_escaped_byte(result, b);
                    } else {
                        result += static_cast<char>(b);
                    }
            }
            i++;
            continue;
        }

        size_t seq_len = 0;
        if ((b & 0xE0) == 0xC0)       { seq_len = 2; }
        else if ((b & 0xF0) == 0xE0)   { seq_len = 3; }
        else if ((b & 0xF8) == 0xF0)   { seq_len = 4; }

        bool is_valid_utf8 = (seq_len >= 2 && i + seq_len <= s.size());
        if (is_valid_utf8) {
            for (size_t j = 1; j < seq_len; ++j) {
                unsigned char cb = static_cast<unsigned char>(s[i + j]);
                if ((cb & 0xC0) != 0x80) { is_valid_utf8 = false; break; }
            }
        }

        if (!is_valid_utf8 || seq_len == 0) {
            append_escaped_byte(result, b);
            i++;
        } else {
            for (size_t j = 0; j < seq_len; ++j) {
                result += s[i + j];
            }
            i += seq_len;
        }
    }

    return result;
}

static std::string extract_content_from_response(const std::string& json_response)
{
    std::string marker = "\"content\"";
    size_t pos = json_response.find(marker);
    if (pos == std::string::npos) return "";

    pos = json_response.find(':', pos + marker.size());
    if (pos == std::string::npos) return "";

    pos = json_response.find('"', pos + 1);
    if (pos == std::string::npos) return "";

    std::string result;
    bool escape = false;
    for (size_t i = pos + 1; i < json_response.size(); ++i) {
        char c = json_response[i];
        if (escape) {
            switch (c) {
                case '"':  result += '"';  break;
                case '\\': result += '\\'; break;
                case 'n':  result += '\n'; break;
                case 't':  result += '\t'; break;
                case 'r':  result += '\r'; break;
                case 'b':  result += '\b'; break;
                case 'f':  result += '\f'; break;
                case 'u': {
                    if (i + 4 < json_response.size()) {
                        std::string hex = json_response.substr(i + 1, 4);
                        try {
                            unsigned int code = std::stoul(hex, nullptr, 16);
                            if (code < 0x80) {
                                result += static_cast<char>(code);
                            } else if (code < 0x800) {
                                result += static_cast<char>(0xC0 | (code >> 6));
                                result += static_cast<char>(0x80 | (code & 0x3F));
                            } else {
                                result += static_cast<char>(0xE0 | (code >> 12));
                                result += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                                result += static_cast<char>(0x80 | (code & 0x3F));
                            }
                            i += 4;
                        } catch (...) {
                            result += c;
                        }
                    } else {
                        result += c;
                    }
                    break;
                }
                default: result += c; break;
            }
            escape = false;
        } else {
            if (c == '\\') {
                escape = true;
            } else if (c == '"') {
                break;
            } else {
                result += c;
            }
        }
    }

    return result;
}

static HINTERNET create_http_connection(const std::string& api_base_url,
                                         std::wstring& out_path,
                                         AIResponse& response)
{
    std::wstring base_url_w(api_base_url.begin(), api_base_url.end());
    std::wstring host;
    size_t protocol_end = base_url_w.find(L"//");
    size_t host_start = (protocol_end == std::wstring::npos) ? 0 : protocol_end + 2;
    size_t path_start = base_url_w.find(L'/', host_start);

    if (path_start == std::wstring::npos) {
        host = base_url_w.substr(host_start);
        out_path = L"/";
    } else {
        host = base_url_w.substr(host_start, path_start - host_start);
        out_path = base_url_w.substr(path_start);
        if (out_path.back() != L'/') out_path += L'/';
    }
    out_path += L"chat/completions";

    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    if (host.find(L':') != std::wstring::npos) {
        size_t colon_pos = host.find(L':');
        std::wstring port_str = host.substr(colon_pos + 1);
        port = static_cast<INTERNET_PORT>(_wtoi(port_str.c_str()));
        host = host.substr(0, colon_pos);
    }

    HINTERNET hSession = WinHttpOpen(
        L"ScreenAIAssistant/5.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        response.error = "Failed to initialize HTTP session (check network)";
        return NULL;
    }

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
    if (!hConnect) {
        response.error = "Failed to connect to API server";
        WinHttpCloseHandle(hSession);
        return NULL;
    }

    return hConnect;
}

static AIResponse do_http_request(HINTERNET hConnect,
                                   const std::wstring& path,
                                   const std::string& api_key,
                                   const std::string& json_body)
{
    AIResponse response;
    response.success = false;

    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"POST",
        path.c_str(),
        NULL,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);

    if (!hRequest) {
        response.error = "Failed to create HTTP request";
        return response;
    }

    int timeouts[] = {20000, 30000, 60000, 120000};
    WinHttpSetOption(hRequest, WINHTTP_OPTION_RESOLVE_TIMEOUT, &timeouts[0], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeouts[1], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_SEND_TIMEOUT, &timeouts[2], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeouts[3], sizeof(int));

    std::wstring headers = L"Content-Type: application/json; charset=utf-8\r\n"
                           L"Authorization: Bearer " + std::wstring(api_key.begin(), api_key.end());

    WinHttpAddRequestHeaders(hRequest, headers.c_str(),
                             static_cast<DWORD>(headers.length()), WINHTTP_ADDREQ_FLAG_ADD);

    BOOL bResults = WinHttpSendRequest(
        hRequest,
        WINHTTP_NO_ADDITIONAL_HEADERS,
        0,
        (LPVOID)json_body.data(),
        static_cast<DWORD>(json_body.size()),
        static_cast<DWORD>(json_body.size()),
        0);

    if (!bResults) {
        DWORD err = GetLastError();
        std::string errMsg = "HTTP send failed (Error " + std::to_string(err) + ")";
        if (err == 12002) errMsg = "Connection timed out - check your network/proxy for api.deepseek.com";
        else if (err == 12029) errMsg = "Cannot connect to API server - check base URL";
        else if (err == 12037) errMsg = "SSL/TLS certificate error - try checking system time";
        response.error = errMsg;
        WinHttpCloseHandle(hRequest);
        return response;
    }

    bResults = WinHttpReceiveResponse(hRequest, NULL);
    if (!bResults) {
        DWORD err = GetLastError();
        std::string errMsg = "Receive failed (Error " + std::to_string(err) + ")";
        if (err == 12002) errMsg = "Response timeout - DeepSeek may be slow, please wait and retry";
        else if (err == 12152) errMsg = "Server closed connection unexpectedly";
        response.error = errMsg;
        WinHttpCloseHandle(hRequest);
        return response;
    }

    DWORD httpCode = 0;
    DWORD httpCodeSize = sizeof(httpCode);
    WinHttpQueryHeaders(hRequest,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &httpCode, &httpCodeSize, WINHTTP_NO_HEADER_INDEX);

    std::string response_data;
    DWORD bytesAvailable = 0;
    do {
        bytesAvailable = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &bytesAvailable)) break;
        if (bytesAvailable == 0) break;

        std::vector<char> buffer(bytesAvailable + 1);
        DWORD bytesDownloaded = 0;
        if (WinHttpReadData(hRequest, buffer.data(), bytesAvailable, &bytesDownloaded)) {
            buffer[bytesDownloaded] = '\0';
            response_data.append(buffer.data(), bytesDownloaded);
        }
    } while (bytesAvailable > 0);

    WinHttpCloseHandle(hRequest);

    if (httpCode != 200) {
        response.error = "HTTP error " + std::to_string(httpCode) + ": " + response_data;
        return response;
    }

    std::string content = extract_content_from_response(response_data);
    if (content.empty()) {
        response.error = "Failed to parse AI response: " + response_data;
        return response;
    }

    response.success = true;
    response.content = content;
    return response;
}

AIResponse ask_openai(const std::string& api_key,
                      const std::string& api_base_url,
                      const std::string& model,
                      const std::string& screen_text,
                      const std::string& user_question,
                      const std::vector<ChatMessage>& conversation_history)
{
    AIResponse response;
    response.success = false;

    std::wstring path;
    HINTERNET hConnect = create_http_connection(api_base_url, path, response);
    if (!hConnect) return response;

    std::string system_prompt = "You are a helpful learning assistant. "
                                "The user captured a screenshot of their screen (code, document, webpage, etc) and wants to ask about it. "
                                "The text below was extracted from the screenshot via OCR (it may have formatting issues or errors). "
                                "Use this text to understand what's on screen, but answer using BOTH: "
                                "(1) what you can infer from the text, AND (2) your own knowledge. "
                                "If it's code, explain how it works. If it's a concept, teach it. "
                                "If the OCR text is garbled, do your best to interpret. "
                                "Maintain context from the conversation history when answering follow-up questions. "
                                "IMPORTANT: Output plain text only. Do NOT use Markdown formatting (no **, *, #, `, ~, >, etc). "
                                "Do NOT use any emoji or special symbols. Just write normal sentences and paragraphs. "
                                "Respond in the same language as the user's question.";

    std::string escaped_screen_text = escape_json_string(screen_text);
    std::string escaped_question = escape_json_string(user_question);

    std::string messages_json;
    messages_json += "{\"role\":\"system\",\"content\":\"" + escape_json_string(system_prompt) + "\"},";

    for (size_t i = 0; i < conversation_history.size(); i++) {
        const ChatMessage& msg = conversation_history[i];
        messages_json += "{\"role\":\"" + msg.role + "\",\"content\":\"" + escape_json_string(msg.content) + "\"},";
    }

    messages_json += "{\"role\":\"user\",\"content\":\"Screen text:\\n" + escaped_screen_text + "\\n\\nQuestion: " + escaped_question + "\"}";

    std::string json_body = "{"
        "\"model\":\"" + model + "\","
        "\"messages\":[" + messages_json + "],"
        "\"max_tokens\":4096"
        "}";

    int maxRetries = 2;
    AIResponse resp;
    for (int attempt = 0; attempt <= maxRetries; attempt++) {
        resp = do_http_request(hConnect, path, api_key, json_body);
        if (resp.success || attempt == maxRetries) break;
        DWORD errCode = 0;
        if (resp.error.find("12002") != std::string::npos ||
            resp.error.find("timeout") != std::string::npos ||
            resp.error.find("12029") != std::string::npos) {
            Sleep(2000 * (attempt + 1));
            continue;
        }
        break;
    }

    WinHttpCloseHandle(hConnect);

    if (!resp.success && !resp.error.empty()) {
        resp.error += "\n[Debug] URL=" + api_base_url + " Model=" + model
                     + " Key=" + (api_key.size() > 8 ? api_key.substr(0, 8) + "***" : "(empty)");
    }

    return resp;
}

AIResponse ask_openai_stream(const std::string& api_key,
                             const std::string& api_base_url,
                             const std::string& model,
                             const std::string& screen_text,
                             const std::string& user_question,
                             StreamCallback on_delta,
                             const std::vector<ChatMessage>& conversation_history)
{
    AIResponse response;
    response.success = false;

    std::wstring path;
    HINTERNET hConnect = create_http_connection(api_base_url, path, response);
    if (!hConnect) return response;

    std::string system_prompt = "You are a concise learning assistant. "
                                "The user captured a screenshot of their screen (code, document, webpage, etc). "
                                "Below is text extracted via OCR (may have errors). "
                                "Answer briefly but thoroughly - aim for 2-5 paragraphs max. "
                                "Use your own knowledge to supplement what you see in the text. "
                                "If it's code, explain concisely. If it's a concept, teach clearly. "
                                "Maintain context from the conversation history when answering follow-up questions. "
                                "IMPORTANT: Output plain text only. Do NOT use Markdown formatting (no **, *, #, `, ~, >, etc). "
                                "Do NOT use any emoji or special symbols. Just write normal sentences and paragraphs. "
                                "Respond in the same language as the user's question.";

    std::string escaped_screen = escape_json_string(screen_text);
    std::string escaped_q = escape_json_string(user_question);
    std::string escaped_sys = escape_json_string(system_prompt);

    std::string messages_json;
    messages_json += "{\"role\":\"system\",\"content\":\"" + escaped_sys + "\"},";

    for (size_t i = 0; i < conversation_history.size(); i++) {
        const ChatMessage& msg = conversation_history[i];
        messages_json += "{\"role\":\"" + msg.role + "\",\"content\":\"" + escape_json_string(msg.content) + "\"},";
    }

    messages_json += "{\"role\":\"user\",\"content\":\"" + escaped_screen + "\\n\\nQuestion: " + escaped_q + "\"}";

    std::string json_body = "{"
        "\"model\":\"" + model + "\","
        "\"stream\":true,"
        "\"messages\":[" + messages_json + "],"
        "\"max_tokens\":2048"
        "}";

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", path.c_str(),
        NULL, WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_NO_ADDITIONAL_HEADERS, WINHTTP_FLAG_SECURE);

    if (!hRequest) {
        response.error = "Failed to create HTTP request";
        WinHttpCloseHandle(hConnect);
        return response;
    }

    int timeouts[] = {20000, 30000, 60000, 120000};
    WinHttpSetOption(hRequest, WINHTTP_OPTION_RESOLVE_TIMEOUT, &timeouts[0], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeouts[1], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_SEND_TIMEOUT, &timeouts[2], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeouts[3], sizeof(int));

    std::wstring headers = L"Content-Type: application/json; charset=utf-8\r\n"
                           L"Authorization: Bearer " + std::wstring(api_key.begin(), api_key.end());

    BOOL bResults = WinHttpAddRequestHeaders(hRequest, headers.c_str(),
                             static_cast<DWORD>(headers.length()), WINHTTP_ADDREQ_FLAG_ADD);

    bResults = WinHttpSendRequest(hRequest,
        WINHTTP_NO_ADDITIONAL_HEADERS,
        0,
        (LPVOID)json_body.data(),
        static_cast<DWORD>(json_body.size()),
        static_cast<DWORD>(json_body.size()),
        0);

    if (!bResults) {
        DWORD err = GetLastError();
        response.error = "HTTP send failed (Error " + std::to_string(err) + ")";
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        return response;
    }

    bResults = WinHttpReceiveResponse(hRequest, NULL);
    if (!bResults) {
        DWORD err = GetLastError();
        response.error = "Receive failed (Error " + std::to_string(err) + ")";
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        return response;
    }

    DWORD httpCode = 0;
    DWORD httpCodeSize = sizeof(httpCode);
    WinHttpQueryHeaders(hRequest,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        NULL, &httpCode, &httpCodeSize, NULL);

    if (httpCode != 200) {
        DWORD errorSize = 0;
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH, NULL, &errorSize, NULL, NULL);
        std::string errBody(errorSize > 0 ? errorSize : 4096, '\0');
        DWORD bytesRead = 0;
        WinHttpReadData(hRequest, &errBody[0], (DWORD)errBody.size() - 1, &bytesRead);
        errBody.resize(bytesRead);
        response.error = "HTTP error " + std::to_string(httpCode) + ": " + errBody;
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        return response;
    }

    std::string full_content;
    std::string buffer(8192, '\0');
    std::string leftover;
    DWORD bytesRead;

    while (WinHttpReadData(hRequest, &buffer[0], (DWORD)buffer.size() - 1, &bytesRead) && bytesRead > 0) {
        buffer[bytesRead] = '\0';
        std::string chunk = leftover + std::string(buffer.data(), bytesRead);
        leftover.clear();

        size_t pos = 0;
        while (pos < chunk.size()) {
            size_t data_start = chunk.find("data:", pos);
            if (data_start == std::string::npos) {
                leftover = chunk.substr(pos);
                break;
            }

            data_start += 5;
            while (data_start < chunk.size() && (chunk[data_start] == ' ' || chunk[data_start] == '\t'))
                data_start++;

            size_t line_end = chunk.find("\n", data_start);
            if (line_end == std::string::npos) {
                leftover = chunk.substr(data_start);
                break;
            }
            if (line_end > data_start && chunk[line_end-1] == '\r') line_end--;

            std::string line = chunk.substr(data_start, line_end - data_start);
            pos = line_end + 1;
            if (pos < chunk.size() && chunk[pos] == '\r') pos++;
            if (pos < chunk.size() && chunk[pos] == '\n') pos++;

            if (line == "[DONE]") continue;
            if (line.empty()) continue;

            try {
                size_t content_pos = line.find("\"content\":\"");
                if (content_pos != std::string::npos) {
                    content_pos += 11;
                    std::string delta;
                    for (size_t i = content_pos; i < line.size(); i++) {
                        if (line[i] == '\\' && i+1 < line.size()) {
                            char c = line[++i];
                            switch(c) {
                                case 'n': delta += '\n'; break;
                                case 'r': delta += '\r'; break;
                                case 't': delta += '\t'; break;
                                case '"': delta += '"'; break;
                                case '\\': delta += '\\'; break;
                                case 'u': {
                                    if (i + 4 < line.size()) {
                                        std::string hex = line.substr(i + 1, 4);
                                        try {
                                            unsigned int code = std::stoul(hex, nullptr, 16);
                                            if (code < 0x80) {
                                                delta += static_cast<char>(code);
                                            } else if (code < 0x800) {
                                                delta += static_cast<char>(0xC0 | (code >> 6));
                                                delta += static_cast<char>(0x80 | (code & 0x3F));
                                            } else {
                                                delta += static_cast<char>(0xE0 | (code >> 12));
                                                delta += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                                                delta += static_cast<char>(0x80 | (code & 0x3F));
                                            }
                                            i += 4;
                                        } catch (...) {
                                            delta += c;
                                        }
                                    } else {
                                        delta += c;
                                    }
                                    break;
                                }
                                default: delta += c; break;
                            }
                        } else if (line[i] == '"') {
                            break;
                        } else {
                            delta += line[i];
                        }
                    }
                    full_content += delta;
                    if (on_delta) on_delta(delta);
                }
            } catch (const std::exception& e) {
                response.error = "Stream parse error: " + std::string(e.what());
            } catch (...) {
                response.error = "Unknown stream parse error";
            }
        }
    }

    if (!leftover.empty() && !response.error.empty() == false) {
        try {
            size_t content_pos = leftover.find("\"content\":\"");
            if (content_pos != std::string::npos) {
                content_pos += 11;
                std::string delta;
                for (size_t i = content_pos; i < leftover.size(); i++) {
                    if (leftover[i] == '\\' && i+1 < leftover.size()) {
                        char c = leftover[++i];
                        switch(c) {
                            case 'n': delta += '\n'; break;
                            case 'r': delta += '\r'; break;
                            case 't': delta += '\t'; break;
                            case '"': delta += '"'; break;
                            case '\\': delta += '\\'; break;
                            default: delta += c; break;
                        }
                    } else if (leftover[i] == '"') {
                        break;
                    } else {
                        delta += leftover[i];
                    }
                }
                full_content += delta;
                if (on_delta) on_delta(delta);
            }
        } catch (...) {}
    }

    response.success = !full_content.empty();
    response.content = full_content;

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    return response;
}
