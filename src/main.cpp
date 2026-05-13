#include "screen_capture.h"
#include "ocr.h"
#include "ai_client.h"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <richedit.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <string>
#include <cstdlib>
#include <thread>
#include <vector>
#include <fstream>
#include <regex>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")

#define HOTKEY_ID        1
#define ID_INPUT_EDIT    1003
#define ID_SEND_BTN      1001
#define ID_CHAT_RICHEDIT 1004
#define ID_ICON_CHILD    1005

static std::string g_api_key;
static std::string g_api_base_url = "https://api.deepseek.com/v1";
static std::string g_model = "deepseek-chat";

enum AppState { STATE_IDLE, STATE_ACTIVE };
static AppState g_state = STATE_IDLE;

static HWND g_hwndIcon = NULL;
static HWND g_hwndMain = NULL;
static HWND g_hwndHighlight = NULL;
static HWND g_hwndChat = NULL;
static HWND g_hwndOutput = NULL;
static HWND g_hwndInput = NULL;
static HWND g_hwndChatIcon = NULL;

static WNDPROC g_oldInputProc = NULL;

static int g_iconX = 50, g_iconY = 50;
static int g_chatX = 50, g_chatY = 50;
static bool g_dragging = false;
static POINT g_dragOffset = {};

static ScreenRect g_captureRect = {};
static std::vector<unsigned char> g_current_image_data;
static std::string g_current_ocr_text;
static bool g_is_asking = false;
std::string g_last_screenshot_path;
static std::vector<ChatMessage> g_conversation_history;
static const int MAX_HISTORY_ROUNDS = 10;

static void do_capture();
static void exit_active_state();

static std::string get_config_path()
{
    char path[MAX_PATH] = {};
    if (S_OK != SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, path)) return "";
    return std::string(path) + "\\screen-ai-assistant\\config.txt";
}

static void load_config()
{
    std::ifstream f(get_config_path());
    if (!f.is_open()) return;
    std::string line;
    while (std::getline(f, line)) {
        if (line.size() > 7 && line.substr(0, 8) == "api_key=") g_api_key = line.substr(8);
        else if (line.size() > 11 && line.substr(0, 12) == "api_base_url=") g_api_base_url = line.substr(12);
        else if (line.size() > 6 && line.substr(0, 7) == "model=") g_model = line.substr(7);
        else if (line.size() > 7 && line.substr(0, 8) == "chat_x=") g_chatX = atoi(line.substr(8).c_str());
        else if (line.size() > 7 && line.substr(0, 8) == "chat_y=") g_chatY = atoi(line.substr(8).c_str());
        else if (line.size() > 6 && line.substr(0, 7) == "icon_x=") g_iconX = atoi(line.substr(7).c_str());
        else if (line.size() > 6 && line.substr(0, 7) == "icon_y=") g_iconY = atoi(line.substr(7).c_str());
    }
}

static void save_config()
{
    std::string cfgPath = get_config_path();
    size_t lastSlash = cfgPath.find_last_of("\\/");
    if (lastSlash != std::string::npos)
        CreateDirectoryA(cfgPath.substr(0, lastSlash).c_str(), NULL);
    std::ofstream f(cfgPath);
    if (f.is_open()) {
        f << "api_key=" << g_api_key << "\n";
        f << "api_base_url=" << g_api_base_url << "\n";
        f << "model=" << g_model << "\n";
        f << "icon_x=" << g_iconX << "\n";
        f << "icon_y=" << g_iconY << "\n";
    }
}

static std::wstring g_streaming_text;
static bool g_streaming = false;

static bool is_high_surrogate(wchar_t c) { return c >= 0xD800 && c <= 0xDBFF; }
static bool is_low_surrogate(wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; }

static std::wstring clean_output(const std::wstring& text)
{
    std::wstring result;
    result.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (is_high_surrogate(text[i]) && i + 1 < text.size() && is_low_surrogate(text[i+1])) {
            i += 2;
            continue;
        }
        wchar_t c = text[i];
        if (c >= 0x2600 && c <= 0x27BF) { i++; continue; }
        if (c >= 0xFE00 && c <= 0xFE0F) { i++; continue; }
        if (c == 0x200D) { i++; continue; }
        if (c == 0x00A0) { result += L' '; i++; continue; }
        result += c;
        i++;
    }
    return result;
}

static std::wstring strip_markdown(const std::wstring& text)
{
    std::wstring result = text;

    result = std::regex_replace(result, std::wregex(LR"(```[\\s\\S]*?```)"), L"");
    result = std::regex_replace(result, std::wregex(LR"(!\\[(.*?)\\]\\((.*?)\\))"), L"$1");
    result = std::regex_replace(result, std::wregex(LR"(\\[(.*?)\\]\\((.*?)\\))"), L"$1");
    result = std::regex_replace(result, std::wregex(LR"(\\*\\*(.*?)\\*\\*)"), L"$1");
    result = std::regex_replace(result, std::wregex(LR"(__(.+?)__)"), L"$1");
    result = std::regex_replace(result, std::wregex(LR"(\\*(.*?)\\*)"), L"$1");
    result = std::regex_replace(result, std::wregex(LR"(_(.*?)_)"), L"$1");
    result = std::regex_replace(result, std::wregex(LR"(~~(.*?)~~)"), L"$1");
    result = std::regex_replace(result, std::wregex(LR"(`(.*?)`)"), L"$1");
    result = std::regex_replace(result, std::wregex(LR"(^#+\\s*)"), L"");
    result = std::regex_replace(result, std::wregex(LR"(^\\s*[-*+]\\s+)"), L"  - ");
    result = std::regex_replace(result, std::wregex(LR"(^\\s*\\d+\\.\\s+)"), L"  ");
    result = std::regex_replace(result, std::wregex(LR"(^>\\s*)"), L"");

    return result;
}

static void append_chat_text(const std::wstring& text, bool is_user)
{
    if (!g_hwndOutput) return;
    int len = GetWindowTextLengthW(g_hwndOutput);
    SendMessageW(g_hwndOutput, EM_SETSEL, len, len);

    CHARFORMAT2W cf = {};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE | CFM_BOLD;
    cf.crTextColor = is_user ? RGB(25, 103, 210) : RGB(55, 55, 55);
    cf.wWeight = is_user ? FW_BOLD : FW_NORMAL;
    lstrcpyW(cf.szFaceName, L"Segoe UI");
    cf.yHeight = 190;
    SendMessageW(g_hwndOutput, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    SendMessageW(g_hwndOutput, EM_REPLACESEL, FALSE, (LPARAM)(is_user ? L"\nYou: " : L"\nBot: "));

    std::wstring cleaned = clean_output(text);
    if (!is_user) cleaned = strip_markdown(cleaned);

    CHARFORMAT2W cf2 = {};
    cf2.cbSize = sizeof(cf2);
    cf2.dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE;
    cf2.crTextColor = is_user ? RGB(25, 103, 210) : RGB(55, 55, 55);
    lstrcpyW(cf2.szFaceName, L"Segoe UI");
    cf2.yHeight = 190;
    SendMessageW(g_hwndOutput, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf2);
    SendMessageW(g_hwndOutput, EM_REPLACESEL, FALSE, (LPARAM)cleaned.c_str());
    SendMessageW(g_hwndOutput, EM_SCROLLCARET, 0, 0);
}

static void on_stream_delta(const std::string& delta)
{
    if (!g_hwndOutput || !g_streaming) return;

    int needed = MultiByteToWideChar(CP_UTF8, 0, delta.c_str(), -1, NULL, 0);
    std::wstring wdelta(needed - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, delta.c_str(), -1, &wdelta[0], needed);

    wdelta = clean_output(wdelta);

    g_streaming_text += wdelta;

    int totalLen = GetWindowTextLengthW(g_hwndOutput);
    SendMessageW(g_hwndOutput, EM_SETSEL, totalLen, totalLen);

    CHARFORMAT2W cf = {};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE;
    cf.crTextColor = RGB(55, 55, 55);
    lstrcpyW(cf.szFaceName, L"Segoe UI");
    cf.yHeight = 190;
    SendMessageW(g_hwndOutput, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);

    SendMessageW(g_hwndOutput, EM_REPLACESEL, FALSE, (LPARAM)wdelta.c_str());
    SendMessageW(g_hwndOutput, EM_SCROLLCARET, 0, 0);
}

static void submit_question()
{
    if (!g_hwndInput || g_is_asking || g_current_ocr_text.empty()) return;
    wchar_t buf[4096] = {};
    GetWindowTextW(g_hwndInput, buf, 4096);
    std::wstring q(buf);
    if (q.empty()) return;
    SetWindowTextW(g_hwndInput, L"");
    append_chat_text(q, true);

    std::string q_utf8;
    int needed = WideCharToMultiByte(CP_UTF8, 0, q.c_str(), -1, NULL, 0, NULL, NULL);
    q_utf8.resize(needed - 1);
    WideCharToMultiByte(CP_UTF8, 0, q.c_str(), -1, &q_utf8[0], needed, NULL, NULL);

    std::string ocr_text = g_current_ocr_text;
    std::string api_key = g_api_key;
    std::string api_url = g_api_base_url;
    std::string model = g_model;

    ChatMessage user_msg;
    user_msg.role = "user";
    user_msg.content = "Screen text:\n" + ocr_text + "\n\nQuestion: " + q_utf8;
    g_conversation_history.push_back(user_msg);

    g_is_asking = true;
    g_streaming = true;
    g_streaming_text.clear();
    append_chat_text(L"", false);

    std::vector<ChatMessage> history_copy = g_conversation_history;

    std::thread([q_utf8, ocr_text, api_key, api_url, model, history_copy]() {
        AIResponse resp = ask_openai_stream(api_key, api_url, model, ocr_text, q_utf8, on_stream_delta, history_copy);
        g_streaming = false;

        if (resp.success) {
            PostMessageW(g_hwndMain, WM_USER + 1,
                (WPARAM)1, (LPARAM)new std::string(resp.content));
        } else {
            PostMessageW(g_hwndMain, WM_USER + 1,
                (WPARAM)0, (LPARAM)new std::string(resp.error));
        }
    }).detach();
}

static void draw_robot(HDC hdc, int cx, int cy, int size)
{
    int s = max(size / 20, 2);
    int headR = 4 * s;
    int bodyW = 6 * s;
    int bodyH = 5 * s;

    HPEN darkPen = CreatePen(PS_SOLID, max(1, s / 3), RGB(70, 90, 140));
    HPEN lightPen = CreatePen(PS_SOLID, max(1, s / 3), RGB(150, 180, 230));
    HBRUSH bodyBrush = CreateSolidBrush(RGB(200, 220, 250));
    HBRUSH eyeBrush = CreateSolidBrush(RGB(70, 90, 140));
    HBRUSH cheekBrush = CreateSolidBrush(RGB(255, 160, 160));
    HBRUSH antBrush = CreateSolidBrush(RGB(100, 200, 255));

    HPEN oldPen = (HPEN)SelectObject(hdc, darkPen);
    HBRUSH oldBr = (HBRUSH)SelectObject(hdc, bodyBrush);

    Ellipse(hdc, cx - headR, cy - headR * 2 - bodyH, cx + headR, cy - bodyH);
    RoundRect(hdc, cx - bodyW / 2, cy - bodyH, cx + bodyW / 2, cy + 2 * s, 3 * s, 3 * s);

    SelectObject(hdc, antBrush);
    POINT line[3];
    int antX = cx - s, antTop = cy - headR * 2 - bodyH - 3 * s;
    line[0] = {antX, antTop}; line[1] = {cx - s/2, antTop - 2*s}; line[2] = {cx, antTop};
    Polyline(hdc, line, 3);
    line[0].x = cx + s; line[1].x = cx + s/2; Polyline(hdc, line, 3);

    SelectObject(hdc, eyeBrush);
    int eyeY = cy - headR * 2 - bodyH + headR / 3;
    Ellipse(hdc, cx - headR/2 - s, eyeY - s/2, cx - headR/2 + s, eyeY + s/2);
    Ellipse(hdc, cx + headR/2 - s, eyeY - s/2, cx + headR/2 + s, eyeY + s/2);

    SelectObject(hdc, lightPen);
    POINT unused;
    MoveToEx(hdc, cx - headR/2 - s/3, eyeY - s/3, &unused);
    LineTo(hdc, cx - headR/2 + s/3, eyeY - s/3);
    MoveToEx(hdc, cx + headR/2 - s/3, eyeY - s/3, &unused);
    LineTo(hdc, cx + headR/2 + s/3, eyeY - s/3);

    SelectObject(hdc, cheekBrush);
    int cheekY = eyeY + s;
    Ellipse(hdc, cx - headR/2 + s, cheekY - s/3, cx - headR/2 + s*5/3, cheekY + s/3);
    Ellipse(hdc, cx + headR/2 - s*5/3, cheekY - s/3, cx + headR/2 - s/3, cheekY + s/3);

    SelectObject(hdc, darkPen);
    Arc(hdc, cx - s, cy - headR/3, cx + s, cy + headR/3, cx - s, cy, cx + s, cy);

    SelectObject(hdc, lightPen);
    MoveToEx(hdc, cx - bodyW/3, cy - bodyH + 2*s, &unused);
    LineTo(hdc, cx - bodyW/3, cy + s);
    MoveToEx(hdc, cx + bodyW/3, cy - bodyH + 2*s, &unused);
    LineTo(hdc, cx + bodyW/3, cy + s);

    SelectObject(hdc, oldPen); SelectObject(hdc, oldBr);
    DeleteObject(darkPen); DeleteObject(lightPen); DeleteObject(bodyBrush);
    DeleteObject(eyeBrush); DeleteObject(cheekBrush); DeleteObject(antBrush);
}

static LRESULT CALLBACK ChatIconProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            int cx = rc.right / 2, cy = rc.bottom / 2;
            draw_robot(hdc, cx, cy, min(rc.right, rc.bottom));
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN:
            g_dragging = true;
            g_dragOffset.x = GET_X_LPARAM(lParam);
            g_dragOffset.y = GET_Y_LPARAM(lParam);
            SetCapture(hWnd);
            return 0;

        case WM_MOUSEMOVE:
            if (g_dragging && (wParam & MK_LBUTTON) && g_hwndChat) {
                POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ClientToScreen(hWnd, &pt);
                RECT wr;
                GetWindowRect(g_hwndChat, &wr);
                SetWindowPos(g_hwndChat, NULL,
                    pt.x - g_dragOffset.x,
                    pt.y - g_dragOffset.y,
                    0, 0, SWP_NOSIZE | SWP_NOZORDER);
            }
            return 0;

        case WM_LBUTTONUP:
            if (g_dragging) { g_dragging = false; ReleaseCapture(); save_config(); }
            return 0;

        case WM_RBUTTONUP: {
            HMENU menu = CreatePopupMenu();
            AppendMenuA(menu, MF_STRING, 2001, "New Capture (Ctrl+Shift+Z)");
            AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuA(menu, MF_STRING, 2002, "Close Chat");
            POINT cpt; GetCursorPos(&cpt);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cpt.x, cpt.y, 0, hWnd, NULL);
            DestroyMenu(menu);
            if (cmd == 2001) do_capture();
            if (cmd == 2002) exit_active_state();
            return 0;
        }
    }
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK ChatWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_COMMAND:
            if (LOWORD(wParam) == ID_SEND_BTN) { submit_question(); return 0; }
            break;

        case WM_SIZE: {
            int cw = LOWORD(lParam), ch = HIWORD(lParam);
            int iconSz = 44;
            int inputH = 34, btnW = 52;
            int margin = 6;

            if (g_hwndChatIcon)
                MoveWindow(g_hwndChatIcon, margin, margin, iconSz, iconSz, TRUE);
            if (g_hwndOutput)
                MoveWindow(g_hwndOutput, margin + iconSz + 4, margin,
                           cw - margin*2 - iconSz - 4, ch - inputH - margin*2 - 4, TRUE);
            if (g_hwndInput)
                MoveWindow(g_hwndInput, margin, ch - inputH - margin,
                           cw - btnW - margin*2, inputH, TRUE);
            HWND sendBtn = GetDlgItem(hWnd, ID_SEND_BTN);
            if (sendBtn)
                MoveWindow(sendBtn, cw - btnW - margin, ch - inputH - margin + 2,
                           btnW, inputH - 4, TRUE);
            break;
        }

        case WM_NCHITTEST: {
            RECT rc;
            GetClientRect(hWnd, &rc);
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hWnd, &pt);
            int border = 6;
            if (pt.x <= border && pt.y <= border) return HTTOPLEFT;
            if (pt.x >= rc.right-border && pt.y <= border) return HTTOPRIGHT;
            if (pt.x <= border && pt.y >= rc.bottom-border) return HTBOTTOMLEFT;
            if (pt.x >= rc.right-border && pt.y >= rc.bottom-border) return HTBOTTOMRIGHT;
            if (pt.x <= border) return HTLEFT;
            if (pt.x >= rc.right-border) return HTRIGHT;
            if (pt.y <= border) return HTTOP;
            if (pt.y >= rc.bottom-border) return HTBOTTOM;
            return HTCLIENT;
        }
    }
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

static void enter_active_state()
{
    if (g_state == STATE_ACTIVE) return;
    g_state = STATE_ACTIVE;

    if (g_hwndIcon) ShowWindow(g_hwndIcon, SW_HIDE);

    HINSTANCE hInst = GetModuleHandle(NULL);

    WNDCLASSEXA wcHi = {};
    wcHi.cbSize = sizeof(wcHi);
    wcHi.lpfnWndProc = [](HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) -> LRESULT {
        if (uMsg == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rc; GetClientRect(hWnd, &rc);

            HDC memDc = CreateCompatibleDC(hdc);
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = rc.right;
            bmi.bmiHeader.biHeight = -rc.bottom;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            void* pvBits = nullptr;
            HBITMAP bmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
            HBITMAP oldBmp = (HBITMAP)SelectObject(memDc, bmp);

            DWORD* pixels = (DWORD*)pvBits;
            int totalPix = rc.right * rc.bottom;
            for (int i = 0; i < totalPix; i++) {
                ((unsigned char*)&pixels[i])[3] = 0;
                pixels[i] = 0xFFFFE080;
            }
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDc, 0, 0, SRCCOPY);
            SelectObject(memDc, oldBmp);
            DeleteObject(bmp); DeleteDC(memDc);

            HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 200, 60));
            HPEN oldPen = (HPEN)SelectObject(hdc, pen);
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            RoundRect(hdc, 1, 1, rc.right-1, rc.bottom-1, 10, 10);
            SelectObject(hdc, oldPen); DeleteObject(pen);

            EndPaint(hWnd, &ps);
            return 0;
        }
        return DefWindowProcA(hWnd, uMsg, wParam, lParam);
    };
    wcHi.hInstance = hInst;
    wcHi.lpszClassName = "HighlightOverlay";
    RegisterClassExA(&wcHi);

    g_hwndHighlight = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        "HighlightOverlay", "", WS_POPUP | WS_VISIBLE,
        g_captureRect.x, g_captureRect.y, g_captureRect.width, g_captureRect.height,
        NULL, NULL, hInst, NULL);
    SetLayeredWindowAttributes(g_hwndHighlight, 0, 38, LWA_ALPHA);

    WNDCLASSEXA wcChat = {};
    wcChat.cbSize = sizeof(wcChat);
    wcChat.lpfnWndProc = ChatWndProc;
    wcChat.hInstance = hInst;
    wcChat.lpszClassName = "SAIChatWin";
    wcChat.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassExA(&wcChat);

    WNDCLASSEXA wcCI = {};
    wcCI.cbSize = sizeof(wcCI);
    wcCI.lpfnWndProc = ChatIconProc;
    wcCI.hInstance = hInst;
    wcCI.lpszClassName = "SAIChatIcon";
    RegisterClassExA(&wcCI);

    RECT workArea;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &workArea, 0);

    int iconSz = 44;
    int inputH = 36;
    int margin = 8;
    int clientW = 380;
    int minClientH = 420;

    int maxClientH = workArea.bottom - workArea.top - 40;
    int desiredClientH = g_captureRect.height + 100;
    int clientH = min(desiredClientH, maxClientH);
    if (clientH < minClientH) clientH = minClientH;

    RECT winRect = {0, 0, clientW, clientH};
    AdjustWindowRectEx(&winRect,
        WS_THICKFRAME | WS_POPUP | WS_SYSMENU | WS_CLIPCHILDREN,
        FALSE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
    int winW = winRect.right - winRect.left;
    int winH = winRect.bottom - winRect.top;

    int chatX = g_captureRect.x + g_captureRect.width + 15;
    int chatY = g_captureRect.y;

    if (chatX + winW > workArea.right - 5)
        chatX = g_captureRect.x - winW - 15;
    if (chatX < 5) chatX = 5;
    if (chatY + winH > workArea.bottom - 5)
        chatY = workArea.bottom - winH - 5;
    if (chatY < workArea.top + 5) chatY = workArea.top + 5;

    g_hwndChat = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        "SAIChatWin", "AI Assistant",
        WS_POPUP | WS_VISIBLE | WS_THICKFRAME | WS_CLIPCHILDREN | WS_SYSMENU,
        chatX, chatY, winW, winH,
        NULL, NULL, hInst, NULL);

    g_hwndChatIcon = CreateWindowExA(0, "SAIChatIcon", "",
        WS_CHILD | WS_VISIBLE,
        margin, margin, iconSz, iconSz, g_hwndChat, (HMENU)ID_ICON_CHILD, hInst, NULL);

    int textX = margin + iconSz + 6;
    int textW = clientW - textX - margin;
    int textH = clientH - inputH - margin * 2 - 4;

    g_hwndOutput = CreateWindowExA(WS_EX_CLIENTEDGE, RICHEDIT_CLASSA, "",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_READONLY |
        ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL,
        textX, margin, textW, textH, g_hwndChat,
        (HMENU)ID_CHAT_RICHEDIT, hInst, NULL);

    CHARFORMAT2W cf = {};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_FACE | CFM_SIZE;
    lstrcpyW(cf.szFaceName, L"Segoe UI");
    cf.yHeight = 190;
    cf.crTextColor = RGB(55, 55, 55);
    SendMessageW(g_hwndOutput, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
    SendMessageW(g_hwndOutput, EM_SETBKGNDCOLOR, 0, (LPARAM)RGB(252, 252, 255));

    g_hwndInput = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        margin, clientH - inputH - margin, clientW - 66, inputH, g_hwndChat, (HMENU)ID_INPUT_EDIT, hInst, NULL);

    g_oldInputProc = (WNDPROC)GetWindowLongPtrW(g_hwndInput, GWLP_WNDPROC);
    SetWindowLongPtrW(g_hwndInput, GWLP_WNDPROC, (LONG_PTR)(WNDPROC)
        [](HWND hEdit, UINT uMsg, WPARAM wParam, LPARAM lParam) -> LRESULT {
            if (uMsg == WM_KEYDOWN && wParam == VK_RETURN) { submit_question(); return 0; }
            if (uMsg == WM_CHAR && wParam == VK_RETURN) return 0;
            return CallWindowProc(g_oldInputProc, hEdit, uMsg, wParam, lParam);
        });

    HWND sendBtn = CreateWindowExA(0, "BUTTON", "Send",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        clientW - 58, clientH - inputH - margin + 2, 52, inputH - 4, g_hwndChat, (HMENU)ID_SEND_BTN, hInst, NULL);

    HFONT uiFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_OUTLINE_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SendMessageW(g_hwndInput, WM_SETFONT, (WPARAM)uiFont, TRUE);
    SendMessageW(sendBtn, WM_SETFONT, (WPARAM)uiFont, TRUE);

    SetWindowTextW(g_hwndOutput, L"Hi! I can see your screenshot. Ask me anything about it!");
    SetFocus(g_hwndInput);
}

static void exit_active_state()
{
    if (g_state == STATE_IDLE) return;
    g_state = STATE_IDLE;
    if (g_hwndHighlight) { DestroyWindow(g_hwndHighlight); g_hwndHighlight = NULL; }
    if (g_hwndChat) {
        RECT r; GetWindowRect(g_hwndChat, &r);
        g_chatX = r.left; g_chatY = r.top;
        DestroyWindow(g_hwndChat); g_hwndChat = NULL;
        g_hwndOutput = NULL; g_hwndInput = NULL; g_hwndChatIcon = NULL;
    }
    if (g_hwndIcon) ShowWindow(g_hwndIcon, SW_SHOW);
    g_current_image_data.clear();
    g_current_ocr_text.clear();
    g_conversation_history.clear();
}

static void do_capture()
{
    exit_active_state();

    ScreenRect rect;
    if (!select_screen_region(rect)) return;

    g_captureRect = rect;
    g_current_image_data = capture_screen_region(rect.x, rect.y, rect.width, rect.height);

    if (!g_current_image_data.empty()) {
        enter_active_state();

        auto ocr_thread = []() {
            g_current_ocr_text = perform_ocr_from_memory(g_current_image_data);
            PostMessageW(g_hwndMain, WM_USER + 2, g_current_ocr_text.empty() ? 0 : 1, 0);
        };
        std::thread(ocr_thread).detach();
    }
}

static LRESULT CALLBACK MainWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_CREATE:
            g_hwndMain = hWnd;
            set_main_window_handle(hWnd);
            init_dpi();
            return 0;

        case WM_USER + 1: {
            g_is_asking = false;
            bool success = (wParam != 0);
            std::string* msg_ptr = (std::string*)lParam;
            if (!msg_ptr) break;
            std::string content = *msg_ptr;
            delete msg_ptr;

            if (success) {
                g_streaming_text.clear();

                ChatMessage assistant_msg;
                assistant_msg.role = "assistant";
                assistant_msg.content = content;
                g_conversation_history.push_back(assistant_msg);

                while ((int)g_conversation_history.size() > MAX_HISTORY_ROUNDS * 2) {
                    g_conversation_history.erase(g_conversation_history.begin());
                    g_conversation_history.erase(g_conversation_history.begin());
                }
            } else {
                int wlen = MultiByteToWideChar(CP_UTF8, 0, content.c_str(), -1, NULL, 0);
                std::wstring wcontent(wlen - 1, 0);
                MultiByteToWideChar(CP_UTF8, 0, content.c_str(), -1, &wcontent[0], wlen);
                append_chat_text(L"[Error] " + wcontent, false);
            }
            if (g_hwndInput) SetFocus(g_hwndInput);
            break;
        }

        case WM_USER + 2: {
            if (g_hwndOutput) {
                int ocr_len = (int)g_current_ocr_text.size();
                SetWindowTextW(g_hwndOutput,
                    L"Hi! I've captured this area. Ask me anything about it!");
            }
            break;
        }

        case WM_HOTKEY:
            if (wParam == HOTKEY_ID) do_capture();
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

static void enable_auto_start()
{
    HKEY hKey;
    char exePath[MAX_PATH] = {};
    GetModuleFileNameA(NULL, exePath, MAX_PATH);
    std::string cmd = "\"" + std::string(exePath) + "\"";
    if (RegOpenKeyExA(HKEY_CURRENT_USER,
        "Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegSetValueExA(hKey, "ScreenAIAssistant", 0, REG_SZ,
            (const BYTE*)cmd.c_str(), (DWORD)(cmd.size() + 1));
        RegCloseKey(hKey);
    }
}

int WINAPI real_win_main(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow)
{
    load_config();

    LPWSTR* argvW = CommandLineToArgvW(GetCommandLineW(), &__argc);
    for (int i = 1; i < __argc; ++i) {
        char arg[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, argvW[i], -1, arg, sizeof(arg), NULL, NULL);
        std::string s(arg);
        if ((s == "--api-key" || s == "-k") && i + 1 < __argc) {
            WideCharToMultiByte(CP_UTF8, 0, argvW[i+1], -1, arg, sizeof(arg), NULL, NULL);
            g_api_key = arg; i++;
        } else if ((s == "--api-base-url" || s == "-u") && i + 1 < __argc) {
            WideCharToMultiByte(CP_UTF8, 0, argvW[i+1], -1, arg, sizeof(arg), NULL, NULL);
            g_api_base_url = arg; i++;
        } else if ((s == "--model" || s == "-m") && i + 1 < __argc) {
            WideCharToMultiByte(CP_UTF8, 0, argvW[i+1], -1, arg, sizeof(arg), NULL, NULL);
            g_model = arg; i++;
        } else if (s == "--help" || s == "-h") {
            MessageBoxA(NULL,
                "Screen-Aware AI Learning Assistant v5.2\n\n"
                "Hotkey: Ctrl+Shift+Z\nRight-click robot for menu.",
                "Screen AI Assistant", MB_OK | MB_ICONINFORMATION);
            LocalFree(argvW);
            return 0;
        }
    }
    LocalFree(argvW);

    if (g_api_key.empty()) {
        static bool setupDone = false;

        WNDCLASSEXA wcSetup = {};
        wcSetup.cbSize = sizeof(wcSetup);
        wcSetup.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
            if (m == WM_COMMAND && LOWORD(w) == IDOK) {
                char buf[512] = {};
                GetDlgItemTextA(h, 100, buf, sizeof(buf)); g_api_key = buf;
                GetDlgItemTextA(h, 101, buf, sizeof(buf));
                if (strlen(buf) > 0) g_api_base_url = buf;
                GetDlgItemTextA(h, 102, buf, sizeof(buf));
                if (strlen(buf) > 0) g_model = buf;
                save_config(); setupDone = true; DestroyWindow(h); return 0;
            }
            if (m == WM_CLOSE) { setupDone = true; DestroyWindow(h); return 0; }
            return DefWindowProcA(h, m, w, l);
        };
        wcSetup.hInstance = hInst;
        wcSetup.lpszClassName = "SAISetup";
        wcSetup.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
        RegisterClassExA(&wcSetup);

        HWND setupDlg = CreateWindowExA(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            "SAISetup", "Screen AI Assistant - Setup",
            WS_POPUP | WS_CAPTION | WS_SYSMENU,
            CW_USEDEFAULT, CW_USEDEFAULT, 440, 300, NULL, NULL, hInst, NULL);

        CreateWindowExA(0, "STATIC", "Enter your API key to start:",
            WS_CHILD | WS_VISIBLE | SS_CENTER, 20, 15, 400, 24, setupDlg, NULL, hInst, NULL);
        CreateWindowExA(0, "STATIC", "API Key:",
            WS_CHILD | WS_VISIBLE | SS_RIGHT, 30, 55, 90, 22, setupDlg, NULL, hInst, NULL);
        CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 125, 52, 280, 26, setupDlg, (HMENU)100, hInst, NULL);
        CreateWindowExA(0, "STATIC", "Base URL:",
            WS_CHILD | WS_VISIBLE | SS_RIGHT, 30, 95, 90, 22, setupDlg, NULL, hInst, NULL);
        CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "https://api.openai.com/v1",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 145, 92, 260, 26, setupDlg, (HMENU)101, hInst, NULL);
        CreateWindowExA(0, "STATIC", "Model:",
            WS_CHILD | WS_VISIBLE | SS_RIGHT, 30, 135, 90, 22, setupDlg, NULL, hInst, NULL);
        CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "deepseek-chat",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 125, 132, 260, 26, setupDlg, (HMENU)102, hInst, NULL);
        CreateWindowExA(0, "BUTTON", "Start",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 170, 195, 100, 34, setupDlg, (HMENU)IDOK, hInst, NULL);

        HFONT uiFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_OUTLINE_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        EnumChildWindows(setupDlg, [](HWND h, LPARAM lp) -> BOOL {
            SendMessageW(h, WM_SETFONT, (WPARAM)lp, TRUE); return TRUE;
        }, (LPARAM)uiFont);

        ShowWindow(setupDlg, SW_SHOW);
        SetForegroundWindow(setupDlg);
        SetFocus(GetDlgItem(setupDlg, 100));

        MSG dmsg;
        while (!setupDone && GetMessage(&dmsg, NULL, 0, 0))
            if (!IsDialogMessage(setupDlg, &dmsg)) { TranslateMessage(&dmsg); DispatchMessage(&dmsg); }
        DeleteObject(uiFont);
    }

    if (g_api_key.empty()) return 1;

#ifdef DEFAULT_TESSERACT_DIR
    set_tesseract_path(DEFAULT_TESSERACT_DIR);
#endif

    InitCommonControls();
    LoadLibraryA("riched20.dll");

    WNDCLASSEXA wcMain = {};
    wcMain.cbSize = sizeof(wcMain);
    wcMain.lpfnWndProc = MainWndProc;
    wcMain.hInstance = hInst;
    wcMain.lpszClassName = "SAIMain";
    RegisterClassExA(&wcMain);

    HWND mainWnd = CreateWindowExA(0, "SAIMain", "", 0, 0, 0, 0, 0, NULL, NULL, hInst, NULL);

    enable_auto_start();
    RegisterHotKey(mainWnd, HOTKEY_ID, MOD_CONTROL | MOD_SHIFT, 0x5A);

    WNDCLASSEXA wcIcon = {};
    wcIcon.cbSize = sizeof(wcIcon);
    wcIcon.lpfnWndProc = [](HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) -> LRESULT {
        switch (uMsg) {
            case WM_PAINT: {
                PAINTSTRUCT ps;
                HDC hdc = BeginPaint(hWnd, &ps);
                RECT rc; GetClientRect(hWnd, &rc);
                int cx = rc.right / 2, cy = rc.bottom / 2;

                HDC memDc = CreateCompatibleDC(hdc);
                BITMAPINFO bmi = {};
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = rc.right;
                bmi.bmiHeader.biHeight = -rc.bottom;
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 32;
                void* pvBits = nullptr;
                HBITMAP bmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
                HBITMAP oldBmp = (HBITMAP)SelectObject(memDc, bmp);

                DWORD* pixels = (DWORD*)pvBits;
                memset(pvBits, 0, rc.right * rc.bottom * 4);
                int r = min(cx, cy) - 3;
                for (int py = -r; py <= r; py++) {
                    for (int px = -r; px <= r; px++) {
                        if (px*px + py*py <= r*r) {
                            double dist = sqrt((double)(px*px + py*py)) / r;
                            int a = 255;
                            if (dist > 0.72) a = (int)(255*(1-(dist-0.72)/0.28));
                            if (a < 0) a = 0;
                            int idx = (cy+py)*rc.right+(cx+px);
                            unsigned char R=220,G=235,B=255;
                            if (dist > 0.80) { double t=(dist-0.80)/0.20;
                                R=(unsigned char)(R+t*(180-R)); G=(unsigned char)(G+t*(210-G)); B=(unsigned char)(B+t*(255-B)); }
                            ((DWORD*)pvBits)[idx] = (a<<24)|(R<<16)|(G<<8)|B;
                        }
                    }
                }
                BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDc, 0, 0, SRCCOPY);
                SelectObject(memDc, oldBmp); DeleteObject(bmp); DeleteDC(memDc);
                draw_robot(hdc, cx, cy+2, min(rc.right, rc.bottom)-8);
                EndPaint(hWnd, &ps);
                return 0;
            }
            case WM_LBUTTONDOWN: {
                g_dragging = true;
                g_dragOffset.x = GET_X_LPARAM(lParam); g_dragOffset.y = GET_Y_LPARAM(lParam);
                SetCapture(hWnd); return 0;
            }
            case WM_MOUSEMOVE:
                if (g_dragging && (wParam & MK_LBUTTON)) {
                    POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                    ClientToScreen(hWnd, &pt);
                    SetWindowPos(g_hwndIcon, NULL, pt.x-g_dragOffset.x, pt.y-g_dragOffset.y,
                                 0, 0, SWP_NOSIZE | SWP_NOZORDER);
                    g_iconX = pt.x-g_dragOffset.x; g_iconY = pt.y-g_dragOffset.y;
                }
                return 0;
            case WM_LBUTTONUP:
                if (g_dragging) { g_dragging = false; ReleaseCapture(); save_config(); }
                return 0;
            case WM_RBUTTONUP: {
                HMENU menu = CreatePopupMenu();
                AppendMenuA(menu, MF_STRING, 3001, "Capture (Ctrl+Shift+Z)");
                AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
                AppendMenuA(menu, MF_STRING, 3002, "Exit");
                POINT cpt; GetCursorPos(&cpt);
                int cmd = TrackPopupMenu(menu, TPM_RETURNCMD|TPM_RIGHTBUTTON, cpt.x, cpt.y, 0, hWnd, NULL);
                DestroyMenu(menu);
                if (cmd == 3001) do_capture();
                if (cmd == 3002) PostQuitMessage(0);
                return 0;
            }
        }
        return DefWindowProcA(hWnd, uMsg, wParam, lParam);
    };
    wcIcon.hInstance = hInst;
    wcIcon.lpszClassName = "SAIIdleIcon";
    RegisterClassExA(&wcIcon);

    g_hwndIcon = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        "SAIIdleIcon", "", WS_POPUP | WS_VISIBLE,
        g_iconX, g_iconY, 52, 52,
        NULL, NULL, hInst, NULL);
    SetLayeredWindowAttributes(g_hwndIcon, 0, 255, LWA_ALPHA);

    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0)) { TranslateMessage(&msg); DispatchMessage(&msg); }

    UnregisterHotKey(mainWnd, HOTKEY_ID);
    save_config();
    return (int)msg.wParam;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrevInst, LPSTR lpCmdLine, int nCmdShow)
{ return real_win_main(hInst, hPrevInst, lpCmdLine, nCmdShow); }

int main(int argc, char* argv[])
{ return real_win_main(GetModuleHandle(NULL), NULL, NULL, SW_SHOW); }
