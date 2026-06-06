#include "ai_client.h"

#include <windows.h>
#include <winhttp.h>
#include <iostream>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")

// Base64 编码表
static const char kBase64Chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static std::string base64_encode(const std::vector<unsigned char>& data)
{
    std::string result;
    result.reserve(((data.size() + 2) / 3) * 4);

    size_t i = 0;
    while (i + 2 < data.size()) {
        unsigned char b1 = data[i++];
        unsigned char b2 = data[i++];
        unsigned char b3 = data[i++];

        result += kBase64Chars[b1 >> 2];
        result += kBase64Chars[((b1 & 0x03) << 4) | (b2 >> 4)];
        result += kBase64Chars[((b2 & 0x0F) << 2) | (b3 >> 6)];
        result += kBase64Chars[b3 & 0x3F];
    }

    if (i < data.size()) {
        unsigned char b1 = data[i++];
        result += kBase64Chars[b1 >> 2];

        if (i < data.size()) {
            unsigned char b2 = data[i++];
            result += kBase64Chars[((b1 & 0x03) << 4) | (b2 >> 4)];
            result += kBase64Chars[(b2 & 0x0F) << 2];
            result += '=';
        } else {
            result += kBase64Chars[(b1 & 0x03) << 4];
            result += "==";
        }
    }

    return result;
}

static std::string escape_json_string(const std::string& s)
{
    std::string result;
    result.reserve(s.size() * 2);

    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = static_cast<unsigned char>(s[i]);

        switch (c) {
            case '"':  result += "\\\""; break;
            case '\\': result += "\\\\"; break;
            case '\b': result += "\\b";  break;
            case '\f': result += "\\f";  break;
            case '\n': result += "\\n";  break;
            case '\r': result += "\\r";  break;
            case '\t': result += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    result += buf;
                } else {
                    result += c;
                }
        }
    }

    return result;
}

// 从 SSE 数据中提取 "text" 字段
static bool extract_text_field(const std::string& json_line, std::string& out_text)
{
    // 简单解析：找 "text":"..."
    size_t text_pos = json_line.find("\"text\"");
    if (text_pos == std::string::npos) return false;

    size_t colon_pos = json_line.find(':', text_pos);
    if (colon_pos == std::string::npos) return false;

    size_t quote_start = json_line.find('"', colon_pos);
    if (quote_start == std::string::npos) return false;

    quote_start++; // 跳过开始的引号

    out_text.clear();
    for (size_t i = quote_start; i < json_line.size(); i++) {
        if (json_line[i] == '\\' && i + 1 < json_line.size()) {
            char next = json_line[++i];
            switch (next) {
                case 'n': out_text += '\n'; break;
                case 'r': out_text += '\r'; break;
                case 't': out_text += '\t'; break;
                case '"': out_text += '"'; break;
                case '\\': out_text += '\\'; break;
                default: out_text += next; break;
            }
        } else if (json_line[i] == '"') {
            return true; // 找到结束引号
        } else {
            out_text += json_line[i];
        }
    }

    return !out_text.empty();
}

AIResponse ask_vision_stream(const std::vector<unsigned char>& image_data,
                             const std::string& user_question,
                             StreamCallback on_delta)
{
    AIResponse response;
    response.success = false;

    // 1. Base64 编码图像
    std::string image_base64 = base64_encode(image_data);

    // 2. 构建 JSON body
    std::string escaped_question = escape_json_string(user_question);
    std::string json_body = "{"
        "\"image_base64\":\"" + image_base64 + "\","
        "\"question\":\"" + escaped_question + "\""
        "}";

    // 3. 建立 HTTP 连接到 localhost:8000
    HINTERNET hSession = WinHttpOpen(
        L"ScreenAIAssistant/3.0",
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);

    if (!hSession) {
        response.error = "Failed to initialize HTTP session";
        return response;
    }

    HINTERNET hConnect = WinHttpConnect(hSession, L"127.0.0.1", 8000, 0);
    if (!hConnect) {
        response.error = "Failed to connect to local backend (127.0.0.1:8000)";
        WinHttpCloseHandle(hSession);
        return response;
    }

    // 4. 创建 HTTP 请求（注意：本地 HTTP，不是 HTTPS）
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"POST",
        L"/api/v1/vision/stream",
        NULL,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        0);  // 不使用 WINHTTP_FLAG_SECURE，因为是 HTTP

    if (!hRequest) {
        response.error = "Failed to create HTTP request";
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return response;
    }

    // 5. 设置超时
    int timeouts[] = {10000, 15000, 30000, 60000};  // Recv 超时设长一点，因为 AI 推理需要时间
    WinHttpSetOption(hRequest, WINHTTP_OPTION_RESOLVE_TIMEOUT, &timeouts[0], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeouts[1], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_SEND_TIMEOUT, &timeouts[2], sizeof(int));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeouts[3], sizeof(int));

    // 6. 设置请求头
    std::wstring headers = L"Content-Type: application/json; charset=utf-8\r\n";
    WinHttpAddRequestHeaders(hRequest, headers.c_str(),
                            static_cast<DWORD>(headers.length()),
                            WINHTTP_ADDREQ_FLAG_ADD);

    // 7. 发送请求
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
        response.error = "HTTP send failed (Error " + std::to_string(err) + ")";
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return response;
    }

    // 8. 接收响应
    bResults = WinHttpReceiveResponse(hRequest, NULL);
    if (!bResults) {
        DWORD err = GetLastError();
        response.error = "Receive failed (Error " + std::to_string(err) + ")";
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return response;
    }

    // 9. 检查 HTTP 状态码
    DWORD httpCode = 0;
    DWORD httpCodeSize = sizeof(httpCode);
    WinHttpQueryHeaders(hRequest,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        NULL, &httpCode, &httpCodeSize, NULL);

    if (httpCode != 200) {
        std::string errBody(4096, '\0');
        DWORD bytesRead = 0;
        WinHttpReadData(hRequest, &errBody[0], (DWORD)errBody.size() - 1, &bytesRead);
        errBody.resize(bytesRead);
        response.error = "HTTP error " + std::to_string(httpCode) + ": " + errBody;
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return response;
    }

    // 10. 读取 SSE 流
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
            // 查找 "data:" 行
            size_t data_start = chunk.find("data:", pos);
            if (data_start == std::string::npos) {
                leftover = chunk.substr(pos);
                break;
            }

            data_start += 5; // 跳过 "data:"
            while (data_start < chunk.size() && (chunk[data_start] == ' ' || chunk[data_start] == '\t'))
                data_start++;

            // 查找行尾
            size_t line_end = chunk.find("\n", data_start);
            if (line_end == std::string::npos) {
                leftover = chunk.substr(data_start - 5); // 保留 "data:" 开始
                break;
            }

            if (line_end > data_start && chunk[line_end - 1] == '\r')
                line_end--;

            std::string line = chunk.substr(data_start, line_end - data_start);
            pos = line_end + 1;
            if (pos < chunk.size() && chunk[pos] == '\r') pos++;
            if (pos < chunk.size() && chunk[pos] == '\n') pos++;

            // 跳过 [DONE] 标记
            if (line == "[DONE]") continue;
            if (line.empty()) continue;

            // 提取 "text" 字段
            std::string text;
            if (extract_text_field(line, text)) {
                full_content += text;
                if (on_delta) on_delta(text);
            }
        }
    }

    // 处理剩余数据
    if (!leftover.empty()) {
        std::string text;
        if (extract_text_field(leftover, text)) {
            full_content += text;
            if (on_delta) on_delta(text);
        }
    }

    response.success = !full_content.empty();
    response.content = full_content;

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    return response;
}
