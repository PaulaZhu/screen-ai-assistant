#pragma once

#include <string>
#include <vector>

struct ScreenRect {
    int x, y, width, height;
};

std::vector<unsigned char> capture_screen();
std::vector<unsigned char> capture_screen_region(int x, int y, int w, int h);
bool save_screenshot_to_file(const std::string& filepath, const std::vector<unsigned char>& image_data);

bool select_screen_region(ScreenRect& out_rect);
void set_main_window_handle(void* hwnd);
void init_dpi();
std::string image_to_base64(const std::vector<unsigned char>& bmp_data);
