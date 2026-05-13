#pragma once

#include <string>
#include <vector>

bool set_tesseract_path(const std::string& tesseract_exe_dir);
std::string perform_ocr(const std::string& image_path);
std::string perform_ocr_from_memory(const std::vector<unsigned char>& image_data);
