#include "screen_capture.h"
#include "ai_client.h"
#include "app_constants.h"
#include "secure_storage.h"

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
#include <queue>
#include <mutex>

#include <d2d1.h>
#include <dwrite.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "crypt32.lib")

#define HOTKEY_ID        1
#define ID_INPUT_EDIT    1003
#define ID_SEND_BTN      1001
#define ID_CHAT_RICHEDIT 1004
#define ID_ICON_CHILD    1005
#define WM_STREAM_DELTA  (WM_USER + 3)

static bool g_auto_start = false;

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
static bool g_is_asking = false;

// Streaming delta delivery: background thread pushes deltas into this queue
// and posts WM_STREAM_DELTA; the UI thread pops one per message and appends
// to the RichEdit. This naturally interleaves paint messages between deltas.
static std::queue<std::string> g_delta_queue;
static std::mutex g_delta_mutex;

static void do_capture();
static void exit_active_state();

static std::string get_config_path()
{
    char path[MAX_PATH] = {};
    if (S_OK != SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, path)) return "";
    return std::string(path) + "\\screen-ai-assistant\\config.txt";
}

// Try to parse a `key=value` line. Returns true and writes the (raw) value
// to `out` if the line matches. The previous version of this function used
// hand-rolled `substr` checks with off-by-one lengths that silently dropped
// `api_base_url=` and `model=` entries on load.
static bool kv_match(const std::string& line, const char* key, std::string& out)
{
    size_t klen = strlen(key);
    if (line.size() <= klen) return false;
    if (line.compare(0, klen, key) != 0) return false;
    if (line[klen] != '=') return false;
    out = line.substr(klen + 1);
    return true;
}

static void load_config()
{
    std::ifstream f(get_config_path());
    if (!f.is_open()) return;
    std::string line, val;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if      (kv_match(line, "auto_start",   val)) g_auto_start = (val == "1" || val == "true");
        else if (kv_match(line, "icon_x",       val)) g_iconX = atoi(val.c_str());
        else if (kv_match(line, "icon_y",       val)) g_iconY = atoi(val.c_str());
        else if (kv_match(line, "chat_x",       val)) g_chatX = atoi(val.c_str());
        else if (kv_match(line, "chat_y",       val)) g_chatY = atoi(val.c_str());
    }
}

static void save_config()
{
    std::string cfgPath = get_config_path();
    size_t lastSlash = cfgPath.find_last_of("\\/");
    if (lastSlash != std::string::npos)
        CreateDirectoryA(cfgPath.substr(0, lastSlash).c_str(), NULL);
    std::ofstream f(cfgPath);
    if (!f.is_open()) return;

    f << "auto_start="   << (g_auto_start ? "1" : "0") << "\n";
    f << "icon_x="       << g_iconX << "\n";
    f << "icon_y="       << g_iconY << "\n";
}

// Pick the first available UI font from our preferred list. Cached after
// first call. Falls back to the primary name if all probes miss, on the
// theory that Windows's own font linking will then degrade more gracefully
// than whatever the system default happens to be.
static const wchar_t* pick_ui_font()
{
    static const wchar_t* picked = nullptr;
    if (picked) return picked;

    const wchar_t* candidates[] = {
        app::kUIFontPrimary,
        app::kUIFontFallback1,
        app::kUIFontFallback2,
    };

    HDC hdc = GetDC(NULL);
    for (const wchar_t* name : candidates) {
        LOGFONTW lf = {};
        lf.lfCharSet = DEFAULT_CHARSET;
        lstrcpynW(lf.lfFaceName, name, LF_FACESIZE);
        bool found = false;
        EnumFontFamiliesExW(hdc, &lf,
            [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lParam) -> int {
                *reinterpret_cast<bool*>(lParam) = true;
                return 0;  // stop after first match
            },
            reinterpret_cast<LPARAM>(&found), 0);
        if (found) { picked = name; break; }
    }
    ReleaseDC(NULL, hdc);
    if (!picked) picked = app::kUIFontPrimary;
    return picked;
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
    cf.dwEffects = is_user ? CFE_BOLD : 0;
    lstrcpyW(cf.szFaceName, pick_ui_font());
    cf.yHeight = 190;
    SendMessageW(g_hwndOutput, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    SendMessageW(g_hwndOutput, EM_REPLACESEL, FALSE, (LPARAM)(is_user ? L"\nYou: " : L"\nBot: "));

    std::wstring cleaned = clean_output(text);
    if (!is_user) cleaned = strip_markdown(cleaned);

    CHARFORMAT2W cf2 = {};
    cf2.cbSize = sizeof(cf2);
    cf2.dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE | CFM_BOLD;
    cf2.crTextColor = is_user ? RGB(25, 103, 210) : RGB(55, 55, 55);
    cf2.dwEffects = 0;
    lstrcpyW(cf2.szFaceName, pick_ui_font());
    cf2.yHeight = 190;
    SendMessageW(g_hwndOutput, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf2);
    SendMessageW(g_hwndOutput, EM_REPLACESEL, FALSE, (LPARAM)cleaned.c_str());
    SendMessageW(g_hwndOutput, EM_SCROLLCARET, 0, 0);
}

// Called from the HTTP background thread. Instead of touching the RichEdit
// control directly (which would batch all SendMessage calls before any WM_PAINT
// can run), we push the delta into a queue and post a light message to the main
// window. The UI thread then pops one delta per WM_STREAM_DELTA and appends it
// — which naturally interleaves paint messages between deltas and gives the
// user genuine token-by-token streaming.
static void on_stream_delta(const std::string& delta)
{
    if (!g_streaming) return;
    {
        std::lock_guard<std::mutex> lock(g_delta_mutex);
        g_delta_queue.push(delta);
    }
    PostMessageW(g_hwndMain, WM_STREAM_DELTA, 0, 0);
}

static void submit_question()
{
    if (!g_hwndInput || g_is_asking || g_current_image_data.empty()) return;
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

    std::vector<unsigned char> image_copy = g_current_image_data;

    g_is_asking = true;
    g_streaming = true;
    g_streaming_text.clear();
    append_chat_text(L"", false);

    std::thread([q_utf8, image_copy]() {
        AIResponse resp = ask_vision_stream(image_copy, q_utf8, on_stream_delta);
        // NOTE: Do NOT set g_streaming = false here — that would race with
        // WM_STREAM_DELTA messages still pending in the UI message queue.
        // g_streaming is cleared in the WM_USER+1 handler on the UI thread,
        // which runs AFTER all queued WM_STREAM_DELTA messages.

        if (resp.success) {
            PostMessageW(g_hwndMain, WM_USER + 1,
                (WPARAM)1, (LPARAM)new std::string(resp.content));
        } else {
            PostMessageW(g_hwndMain, WM_USER + 1,
                (WPARAM)0, (LPARAM)new std::string(resp.error));
        }
    }).detach();
}

// Direct2D + DirectWrite emoji rendering.
//
// GDI's TextOut/DrawText renders monochrome glyphs only; modern color emoji
// fonts (Segoe UI Emoji uses the COLR/CPAL tables) need D2D's
// D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT to render with color. We cache
// the factories in process statics and create a fresh DC render target per
// paint (DC render targets are designed to be retargeted via BindDC).
static ID2D1Factory*   g_d2dFactory    = nullptr;
static IDWriteFactory* g_dwriteFactory = nullptr;

static bool ensure_d2d_initialized()
{
    if (g_d2dFactory && g_dwriteFactory) return true;
    if (!g_d2dFactory) {
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory),
            nullptr,
            reinterpret_cast<void**>(&g_d2dFactory));
        if (FAILED(hr)) return false;
    }
    if (!g_dwriteFactory) {
        HRESULT hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&g_dwriteFactory));
        if (FAILED(hr)) return false;
    }
    return true;
}

static void draw_emoji_centered(HDC hdc, int x, int y, int w, int h,
                                const wchar_t* emoji, float font_size_px)
{
    if (!ensure_d2d_initialized()) return;

    IDWriteTextFormat* fmt = nullptr;
    HRESULT hr = g_dwriteFactory->CreateTextFormat(
        app::kEmojiFont, nullptr,
        DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        font_size_px, L"en-us",
        &fmt);
    if (FAILED(hr) || !fmt) return;
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // DC render targets must use B8G8R8A8_UNORM. ALPHA_MODE_IGNORE matches
    // the way our paint code uses a normal GDI HDC without per-pixel alpha
    // tracking — D2D will composite color glyphs onto whatever pixels are
    // already in the DC (e.g. the bubble background drawn first).
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        0, 0,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    ID2D1DCRenderTarget* rt = nullptr;
    hr = g_d2dFactory->CreateDCRenderTarget(&props, &rt);
    if (FAILED(hr) || !rt) { fmt->Release(); return; }

    RECT bind = {x, y, x + w, y + h};
    hr = rt->BindDC(hdc, &bind);
    if (FAILED(hr)) { rt->Release(); fmt->Release(); return; }

    rt->BeginDraw();
    ID2D1SolidColorBrush* brush = nullptr;
    rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &brush);
    if (brush) {
        D2D1_RECT_F box = D2D1::RectF(0.0f, 0.0f,
                                       static_cast<float>(w),
                                       static_cast<float>(h));
        rt->DrawText(emoji, static_cast<UINT32>(wcslen(emoji)),
                     fmt, box, brush,
                     D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        brush->Release();
    }
    rt->EndDraw();
    rt->Release();
    fmt->Release();
}

static LRESULT CALLBACK ChatIconProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            int side = min(rc.right, rc.bottom);
            draw_emoji_centered(hdc, 0, 0, rc.right, rc.bottom,
                                app::kRobotEmoji, side * 0.75f);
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
            AppendMenuW(menu, MF_STRING, 2001, L"重新截图 (Ctrl+Shift+Z)");
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, 2002, L"关闭对话");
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

    g_hwndChat = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"SAIChatWin", L"AI 屏幕助手",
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
    lstrcpyW(cf.szFaceName, pick_ui_font());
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

    HWND sendBtn = CreateWindowExW(0, L"BUTTON", L"发送",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        clientW - 58, clientH - inputH - margin + 2, 52, inputH - 4, g_hwndChat, (HMENU)ID_SEND_BTN, hInst, NULL);

    HFONT uiFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_OUTLINE_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH, pick_ui_font());
    SendMessageW(g_hwndInput, WM_SETFONT, (WPARAM)uiFont, TRUE);
    SendMessageW(sendBtn, WM_SETFONT, (WPARAM)uiFont, TRUE);

    SetWindowTextW(g_hwndOutput, L"你好！我已经看到你截屏的内容了，问我什么都可以。");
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
        PostMessageW(g_hwndMain, WM_USER + 2, 1, 0);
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
            g_streaming = false;  // safe: all WM_STREAM_DELTA messages already processed
            g_is_asking = false;
            bool success = (wParam != 0);
            std::string* msg_ptr = (std::string*)lParam;
            if (!msg_ptr) break;
            std::string content = *msg_ptr;
            delete msg_ptr;

            if (!success) {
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
                SetWindowTextW(g_hwndOutput,
                    L"截图已完成，问我什么都可以。");
            }
            break;
        }

        // WM_STREAM_DELTA runs on the UI thread — the only thread that can
        // safely touch the RichEdit control. Each message pops ONE delta from
        // the shared queue and appends it. Between messages, WM_PAINT can run
        // naturally, giving genuine token-by-token streaming.
        case WM_STREAM_DELTA: {
            if (!g_hwndOutput || !g_streaming) break;

            std::string delta;
            {
                std::lock_guard<std::mutex> lock(g_delta_mutex);
                if (!g_delta_queue.empty()) {
                    delta = g_delta_queue.front();
                    g_delta_queue.pop();
                }
            }

            if (delta.empty()) break;

            int needed = MultiByteToWideChar(CP_UTF8, 0, delta.c_str(), -1, NULL, 0);
            std::wstring wdelta(needed - 1, 0);
            MultiByteToWideChar(CP_UTF8, 0, delta.c_str(), -1, &wdelta[0], needed);

            wdelta = clean_output(wdelta);
            g_streaming_text += wdelta;

            int totalLen = GetWindowTextLengthW(g_hwndOutput);
            SendMessageW(g_hwndOutput, EM_SETSEL, totalLen, totalLen);

            CHARFORMAT2W cf = {};
            cf.cbSize = sizeof(cf);
            cf.dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE | CFM_BOLD;
            cf.crTextColor = RGB(55, 55, 55);
            cf.dwEffects = 0;
            lstrcpyW(cf.szFaceName, pick_ui_font());
            cf.yHeight = 190;
            SendMessageW(g_hwndOutput, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);

            SendMessageW(g_hwndOutput, EM_REPLACESEL, FALSE, (LPARAM)wdelta.c_str());
            SendMessageW(g_hwndOutput, EM_SCROLLCARET, 0, 0);

            // Force immediate repaint so the user sees each token appear.
            // Safe here because we are on the UI thread.
            InvalidateRect(g_hwndOutput, NULL, FALSE);
            UpdateWindow(g_hwndOutput);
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

// Writes/removes the HKCU Run registry value that makes this exe launch
// at sign-in. Driven by `g_auto_start`, which is set by the setup dialog
// (or via config). Never call unconditionally — registering autostart
// without user consent is the textbook PUP behavior.
static void apply_auto_start_preference()
{
    HKEY hKey;
    if (RegOpenKeyExA(HKEY_CURRENT_USER,
        "Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) return;

    if (g_auto_start) {
        char exePath[MAX_PATH] = {};
        GetModuleFileNameA(NULL, exePath, MAX_PATH);
        std::string cmd = "\"" + std::string(exePath) + "\"";
        RegSetValueExA(hKey, "ScreenAIAssistant", 0, REG_SZ,
            reinterpret_cast<const BYTE*>(cmd.c_str()),
            static_cast<DWORD>(cmd.size() + 1));
    } else {
        RegDeleteValueA(hKey, "ScreenAIAssistant");
    }
    RegCloseKey(hKey);
}

int WINAPI real_win_main(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow)
{
    load_config();

    LPWSTR* argvW = CommandLineToArgvW(GetCommandLineW(), &__argc);
    for (int i = 1; i < __argc; ++i) {
        char arg[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, argvW[i], -1, arg, sizeof(arg), NULL, NULL);
        std::string s(arg);
        if (s == "--help" || s == "-h") {
            MessageBoxW(NULL,
                L"屏幕感知 AI 学习助手 v3.0\n\n"
                L"快捷键: Ctrl+Shift+Z\n右键点击桌面机器人打开菜单。",
                L"屏幕感知 AI 助手", MB_OK | MB_ICONINFORMATION);
            LocalFree(argvW);
            return 0;
        }
    }
    LocalFree(argvW);

    InitCommonControls();
    LoadLibraryA("riched20.dll");

    WNDCLASSEXA wcMain = {};
    wcMain.cbSize = sizeof(wcMain);
    wcMain.lpfnWndProc = MainWndProc;
    wcMain.hInstance = hInst;
    wcMain.lpszClassName = "SAIMain";
    RegisterClassExA(&wcMain);

    HWND mainWnd = CreateWindowExA(0, "SAIMain", "", 0, 0, 0, 0, 0, NULL, NULL, hInst, NULL);

    apply_auto_start_preference();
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
                int side = min(rc.right, rc.bottom);
                draw_emoji_centered(hdc, 0, 0, rc.right, rc.bottom,
                                    app::kRobotEmoji, side * 0.65f);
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
                AppendMenuW(menu, MF_STRING, 3001, L"截图 (Ctrl+Shift+Z)");
                AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
                AppendMenuW(menu, MF_STRING, 3002, L"退出");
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
