#include "screen_capture.h"

#include <windows.h>
#include <windowsx.h>
#include <cstring>
#include <fstream>
#include <iostream>

#pragma pack(push, 1)
struct BMPFileHeader {
    uint16_t file_type{0x4D42};
    uint32_t file_size{0};
    uint16_t reserved1{0};
    uint16_t reserved2{0};
    uint32_t offset_data{0};
};

struct BMPInfoHeader {
    uint32_t size{sizeof(BMPInfoHeader)};
    int32_t width{0};
    int32_t height{0};
    uint16_t planes{1};
    uint16_t bit_count{24};
    uint32_t compression{0};
    uint32_t size_image{0};
    int32_t x_pixels_per_meter{0};
    int32_t y_pixels_per_meter{0};
    uint32_t colors_used{0};
    uint32_t colors_important{0};
};
#pragma pack(pop)

static std::vector<unsigned char> pixels_to_bmp(
    const std::vector<unsigned char>& pixels,
    int width,
    int height,
    int row_stride)
{
    const int bmp_row_stride = ((width * 3 + 3) & ~3);
    const int padding = bmp_row_stride - width * 3;

    BMPFileHeader file_header;
    BMPInfoHeader info_header;

    info_header.width = width;
    info_header.height = height;
    info_header.size_image = bmp_row_stride * height;

    file_header.offset_data = sizeof(BMPFileHeader) + sizeof(BMPInfoHeader);
    file_header.file_size = file_header.offset_data + info_header.size_image;

    std::vector<unsigned char> bmp(file_header.file_size);
    std::memcpy(bmp.data(), &file_header, sizeof(file_header));
    std::memcpy(bmp.data() + sizeof(file_header), &info_header, sizeof(info_header));

    size_t dst_offset = file_header.offset_data;
    for (int y = 0; y < height; ++y) {
        const unsigned char* src_row = pixels.data() + y * row_stride;
        for (int x = 0; x < width; ++x) {
            bmp[dst_offset++] = src_row[x * 4 + 0];
            bmp[dst_offset++] = src_row[x * 4 + 1];
            bmp[dst_offset++] = src_row[x * 4 + 2];
        }
        for (int p = 0; p < padding; ++p) {
            bmp[dst_offset++] = 0;
        }
    }

    return bmp;
}

static void ensure_dpi_aware()
{
    static bool done = false;
    if (done) return;
    done = true;

    typedef HRESULT(WINAPI* SetProcessDpiAwarenessFunc)(int);
    HMODULE hShcore = LoadLibraryA("shcore.dll");
    if (hShcore) {
        auto fn = (SetProcessDpiAwarenessFunc)GetProcAddress(hShcore, "SetProcessDpiAwareness");
        if (fn) {
            fn(2);
        }
        FreeLibrary(hShcore);
    } else {
        SetProcessDPIAware();
    }
}

void init_dpi()
{
    ensure_dpi_aware();
}

std::vector<unsigned char> capture_screen()
{
    HDC hScreen = GetDC(NULL);
    int width = GetSystemMetrics(SM_CXSCREEN);
    int height = GetSystemMetrics(SM_CYSCREEN);

    HDC hMem = CreateCompatibleDC(hScreen);
    HBITMAP hBitmap = CreateCompatibleBitmap(hScreen, width, height);
    HBITMAP hOld = (HBITMAP)SelectObject(hMem, hBitmap);

    BitBlt(hMem, 0, 0, width, height, hScreen, 0, 0, SRCCOPY);

    BITMAPINFOHEADER bi = {};
    bi.biSize = sizeof(BITMAPINFOHEADER);
    bi.biWidth = width;
    bi.biHeight = height;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;

    int row_stride = width * 4;
    std::vector<unsigned char> pixels(row_stride * height);

    GetDIBits(hMem, hBitmap, 0, height, pixels.data(),
              (BITMAPINFO*)&bi, DIB_RGB_COLORS);

    SelectObject(hMem, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hMem);
    ReleaseDC(NULL, hScreen);

    return pixels_to_bmp(pixels, width, height, row_stride);
}

std::vector<unsigned char> capture_screen_region(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) w = h = 1;

    HDC hDesktop = GetDC(NULL);
    HDC hScreen = CreateDC(L"DISPLAY", NULL, NULL, NULL);

    int screen_w = GetDeviceCaps(hScreen, HORZRES);
    int screen_h = GetDeviceCaps(hScreen, VERTRES);

    float dpi_scale_x = (float)screen_w / GetSystemMetrics(SM_CXSCREEN);
    float dpi_scale_y = (float)screen_h / GetSystemMetrics(SM_CYSCREEN);

    int phys_x = (int)(x * dpi_scale_x);
    int phys_y = (int)(y * dpi_scale_y);
    int phys_w = max((int)(w * dpi_scale_x), 1);
    int phys_h = max((int)(h * dpi_scale_y), 1);

    HDC hMem = CreateCompatibleDC(hScreen);
    HBITMAP hBitmap = CreateCompatibleBitmap(hScreen, phys_w, phys_h);
    HBITMAP hOld = (HBITMAP)SelectObject(hMem, hBitmap);

    BitBlt(hMem, 0, 0, phys_w, phys_h, hScreen, phys_x, phys_y, SRCCOPY);

    BITMAPINFOHEADER bi = {};
    bi.biSize = sizeof(BITMAPINFOHEADER);
    bi.biWidth = phys_w;
    bi.biHeight = phys_h;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;

    int row_stride = phys_w * 4;
    std::vector<unsigned char> pixels(row_stride * phys_h);

    GetDIBits(hMem, hBitmap, 0, phys_h, pixels.data(),
              (BITMAPINFO*)&bi, DIB_RGB_COLORS);

    SelectObject(hMem, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hMem);
    DeleteDC(hScreen);
    ReleaseDC(NULL, hDesktop);

    return pixels_to_bmp(pixels, phys_w, phys_h, row_stride);
}

bool save_screenshot_to_file(const std::string& filepath, const std::vector<unsigned char>& image_data)
{
    std::ofstream file(filepath, std::ios::binary);
    if (!file.is_open()) {
        std::cerr << "[ERROR] Cannot open file: " << filepath << std::endl;
        return false;
    }
    file.write(reinterpret_cast<const char*>(image_data.data()), image_data.size());
    file.close();
    return true;
}

static HWND g_sel_hwnd = NULL;
static POINT g_sel_start = {};
static POINT g_sel_end = {};
static POINT g_mouse_pos = {};
static bool g_sel_done = false;
static bool g_sel_cancelled = false;
static HWND g_main_hwnd_for_restore = NULL;

static HCURSOR create_red_cross_cursor();

void set_main_window_handle(void* hwnd)
{
    g_main_hwnd_for_restore = (HWND)hwnd;
}

static LRESULT CALLBACK SelOverlayProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);

            HBRUSH dimBrush = CreateSolidBrush(RGB(30, 30, 35));
            FillRect(hdc, &ps.rcPaint, dimBrush);
            DeleteObject(dimBrush);

            if (g_sel_start.x != g_sel_end.x || g_sel_start.y != g_sel_end.y) {
                RECT selRect;
                SetRect(&selRect,
                    min(g_sel_start.x, g_sel_end.x),
                    min(g_sel_start.y, g_sel_end.y),
                    max(g_sel_start.x, g_sel_end.x),
                    max(g_sel_start.y, g_sel_end.y)
                );

                HPEN pen = CreatePen(PS_SOLID, 2, RGB(66, 133, 244));
                HPEN oldPen = (HPEN)SelectObject(hdc, pen);
                HBRUSH selBrush = CreateSolidBrush(RGB(66, 133, 244));
                HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
                Rectangle(hdc, selRect.left, selRect.top, selRect.right, selRect.bottom);
                SelectObject(hdc, oldBrush);
                SelectObject(hdc, oldPen);
                DeleteObject(pen);
                DeleteObject(selBrush);

                char coord[64];
                int rw = abs(g_sel_end.x - g_sel_start.x);
                int rh = abs(g_sel_end.y - g_sel_start.y);
                snprintf(coord, sizeof(coord), "%d x %d", rw, rh);

                HFONT font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                    DEFAULT_CHARSET, OUT_OUTLINE_PRECIS, CLIP_DEFAULT_PRECIS,
                    ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
                HFONT oldFont = (HFONT)SelectObject(hdc, font);
                SetTextColor(hdc, RGB(255, 255, 255));
                SetBkMode(hdc, TRANSPARENT);
                TextOutA(hdc, selRect.left + 4, selRect.top - 20, coord, (int)strlen(coord));
                SelectObject(hdc, oldFont);
                DeleteObject(font);
            }

            HPEN crossPen = CreatePen(PS_SOLID, 1, RGB(255, 80, 80));
            HPEN oldCrossPen = (HPEN)SelectObject(hdc, crossPen);

            int cx = g_mouse_pos.x;
            int cy = g_mouse_pos.y;
            MoveToEx(hdc, cx - 15, cy, NULL);
            LineTo(hdc, cx + 16, cy);
            MoveToEx(hdc, cx, cy - 15, NULL);
            LineTo(hdc, cx, cy + 16);

            SelectObject(hdc, oldCrossPen);
            DeleteObject(crossPen);

            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN:
            g_sel_start.x = GET_X_LPARAM(lParam);
            g_sel_start.y = GET_Y_LPARAM(lParam);
            g_sel_end = g_sel_start;
            SetCapture(hWnd);
            InvalidateRect(hWnd, NULL, TRUE);
            return 0;

        case WM_SETCURSOR:
            SetCursor(create_red_cross_cursor());
            return TRUE;

        case WM_MOUSEMOVE:
            g_mouse_pos.x = GET_X_LPARAM(lParam);
            g_mouse_pos.y = GET_Y_LPARAM(lParam);
            if (wParam & MK_LBUTTON) {
                g_sel_end.x = GET_X_LPARAM(lParam);
                g_sel_end.y = GET_Y_LPARAM(lParam);
                InvalidateRect(hWnd, NULL, TRUE);
            }
            return 0;

        case WM_LBUTTONUP:
            if (GetCapture() == hWnd) ReleaseCapture();
            g_sel_end.x = GET_X_LPARAM(lParam);
            g_sel_end.y = GET_Y_LPARAM(lParam);
            g_sel_done = true;
            DestroyWindow(hWnd);
            return 0;

        case WM_RBUTTONUP:
            if (GetCapture() == hWnd) ReleaseCapture();
            g_sel_cancelled = true;
            DestroyWindow(hWnd);
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                if (GetCapture() == hWnd) ReleaseCapture();
                g_sel_cancelled = true;
                DestroyWindow(hWnd);
                return 0;
            }
            break;

        case WM_DESTROY:
            return 0;
    }
    return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

bool select_screen_region(ScreenRect& out_rect)
{
    g_sel_start = {0, 0};
    g_sel_end = {0, 0};
    g_sel_done = false;
    g_sel_cancelled = false;

    WNDCLASSEXA wc = {};
    wc.cbSize = sizeof(WNDCLASSEXA);
    wc.lpfnWndProc = SelOverlayProc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.hCursor = create_red_cross_cursor();
    wc.lpszClassName = "RegionSelectOverlay";
    RegisterClassExA(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);

    g_sel_hwnd = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
        wc.lpszClassName,
        "",
        WS_POPUP | WS_VISIBLE,
        0, 0, sw, sh,
        NULL, NULL, wc.hInstance, NULL
    );

    SetLayeredWindowAttributes(g_sel_hwnd, 0, 140, LWA_ALPHA);
    ShowWindow(g_sel_hwnd, SW_SHOWMAXIMIZED);
    UpdateWindow(g_sel_hwnd);

    MSG msg;
    while (!g_sel_done && !g_sel_cancelled && IsWindow(g_sel_hwnd)) {
        if (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_HOTKEY || msg.message == WM_QUIT) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        } else {
            Sleep(5);
        }
    }

    g_sel_hwnd = NULL;

    if (g_main_hwnd_for_restore && IsWindow(g_main_hwnd_for_restore)) {
        SetForegroundWindow(g_main_hwnd_for_restore);
        SetFocus(g_main_hwnd_for_restore);
    }

    if (g_sel_cancelled || !g_sel_done) {
        out_rect = {0, 0, 0, 0};
        return false;
    }

    out_rect.x = min(g_sel_start.x, g_sel_end.x);
    out_rect.y = min(g_sel_start.y, g_sel_end.y);
    out_rect.width = abs(g_sel_end.x - g_sel_start.x);
    out_rect.height = abs(g_sel_end.y - g_sel_start.y);

    if (out_rect.width < 10) out_rect.width = 10;
    if (out_rect.height < 10) out_rect.height = 10;

    return true;
}

static HCURSOR g_redCrossCursor = NULL;

static HCURSOR create_red_cross_cursor()
{
    if (g_redCrossCursor) return g_redCrossCursor;

    int size = 32, mid = 15;

    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = size; bi.bV5Height = -size;
    bi.bV5Planes = 1; bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000; bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF; bi.bV5AlphaMask = 0xFF000000;

    HDC hdcScreen = GetDC(NULL);
    void* pvBits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hdcScreen, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    ReleaseDC(NULL, hdcScreen);

    DWORD* pixels = (DWORD*)pvBits;
    for (int i = 0; i < size * size; i++) pixels[i] = 0;

    pixels[mid * size + mid] = 0xFF000000;
    for (int i = 1; i <= 14; i++) {
        pixels[(mid - i) * size + mid] = 0xFFFF0000;
        pixels[(mid + i) * size + mid] = 0xFFFF0000;
        pixels[mid * size + (mid - i)] = 0xFFFF0000;
        pixels[mid * size + (mid + i)] = 0xFFFF0000;
    }

    ICONINFO ii = {};
    ii.fIcon = FALSE; ii.xHotspot = mid; ii.yHotspot = mid;
    ii.hbmColor = hBmp; ii.hbmMask = hBmp;

    g_redCrossCursor = CreateIconIndirect(&ii);
    DeleteObject(hBmp);
    return g_redCrossCursor ? g_redCrossCursor : LoadCursor(NULL, IDC_CROSS);
}

static const char BASE64_TABLE[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string image_to_base64(const std::vector<unsigned char>& bmp_data)
{
    std::string result;
    result.reserve((bmp_data.size() / 3 + 1) * 4);

    size_t i = 0;
    for (; i + 2 < bmp_data.size(); i += 3) {
        unsigned int val = ((unsigned int)bmp_data[i] << 16) |
                           ((unsigned int)bmp_data[i+1] << 8) |
                            (unsigned int)bmp_data[i+2];
        result += BASE64_TABLE[(val >> 18) & 0x3F];
        result += BASE64_TABLE[(val >> 12) & 0x3F];
        result += BASE64_TABLE[(val >> 6) & 0x3F];
        result += BASE64_TABLE[val & 0x3F];
    }

    if (i < bmp_data.size()) {
        unsigned int val = (unsigned int)bmp_data[i] << 16;
        size_t remaining = bmp_data.size() - i;
        if (remaining == 2) val |= (unsigned int)bmp_data[i+1] << 8;

        result += BASE64_TABLE[(val >> 18) & 0x3F];
        result += BASE64_TABLE[(val >> 12) & 0x3F];
        result += (remaining == 2) ? BASE64_TABLE[(val >> 6) & 0x3F] : '=';
        result += '=';
    }

    return result;
}
