#include "ocr.h"

#include <windows.h>
#include <iostream>
#include <fstream>
#include <cstdio>
#include <array>

static std::string g_tesseract_exe;

extern std::string g_last_screenshot_path;

bool set_tesseract_path(const std::string& tesseract_exe_dir)
{
    std::string exe = tesseract_exe_dir + "\\tesseract.exe";

    DWORD attrib = GetFileAttributesA(exe.c_str());
    if (attrib == INVALID_FILE_ATTRIBUTES) {
        std::cerr << "[ERROR] tesseract.exe not found at: " << exe << std::endl;
        return false;
    }

    g_tesseract_exe = exe;
    return true;
}

static std::string get_temp_file_path(const std::string& suffix)
{
    char temp_dir[MAX_PATH];
    GetTempPathA(MAX_PATH, temp_dir);

    char temp_file[MAX_PATH];
    GetTempFileNameA(temp_dir, "scr", 0, temp_file);

    std::string result = temp_file;
    size_t dot_pos = result.rfind('.');
    if (dot_pos != std::string::npos) {
        result = result.substr(0, dot_pos);
    }
    result += suffix;
    return result;
}

static int run_tesseract(const std::string& image_path,
                          const std::string& output_path,
                          std::string& stderr_output)
{
    char cmdline[2048];
    snprintf(cmdline, sizeof(cmdline),
             "\"%s\" \"%s\" \"%s\" --psm 6 --oem 3 -l chi_sim+eng --dpi 300",
            g_tesseract_exe.c_str(),
             image_path.c_str(),
             output_path.c_str());

    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hReadPipe, hWritePipe;
    CreatePipe(&hReadPipe, &hWritePipe, &sa, 0);
    SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    si.hStdError = hWritePipe;
    si.hStdOutput = hWritePipe;
    si.dwFlags = STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi = {};

    BOOL ok = CreateProcessA(
        NULL, cmdline,
        NULL, NULL, TRUE,
        CREATE_NO_WINDOW,
        NULL, NULL,
        &si, &pi
    );

    CloseHandle(hWritePipe);

    if (!ok) {
        CloseHandle(hReadPipe);
        std::cerr << "[ERROR] Failed to start tesseract process" << std::endl;
        return -1;
    }

    WaitForSingleObject(pi.hProcess, 60000);

    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);

    char buf[4096];
    DWORD bytesRead;
    while (ReadFile(hReadPipe, buf, sizeof(buf) - 1, &bytesRead, NULL) && bytesRead > 0) {
        buf[bytesRead] = '\0';
        stderr_output += buf;
    }

    CloseHandle(hReadPipe);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    return static_cast<int>(exit_code);
}

std::string perform_ocr(const std::string& image_path)
{
    if (g_tesseract_exe.empty()) {
        std::cerr << "[ERROR] Tesseract path not set." << std::endl;
        return "";
    }

    size_t last_dot = image_path.rfind('.');
    std::string base_name = (last_dot != std::string::npos)
        ? image_path.substr(0, last_dot)
        : image_path;

    std::string output_path = base_name + "_out";

    std::string tess_err;
    int rc = run_tesseract(image_path, output_path, tess_err);

    if (!tess_err.empty() || rc != 0) {
        std::cerr << "[OCR] Tesseract (rc=" << rc << "): "
                  << (tess_err.empty() ? "(no output)" : tess_err) << std::endl;
    }

    std::string text_file = output_path + ".txt";
    std::ifstream file(text_file);
    std::string text;

    if (file.is_open()) {
        text.assign((std::istreambuf_iterator<char>(file)),
                     std::istreambuf_iterator<char>());
        file.close();
    } else {
        std::cerr << "[ERROR] No output file: " << text_file << std::endl;
    }

    std::remove(text_file.c_str());
    return text;
}

std::string perform_ocr_from_memory(const std::vector<unsigned char>& image_data)
{
    std::string bmp_path = get_temp_file_path(".bmp");

    {
        std::ofstream f(bmp_path, std::ios::binary);
        if (!f.is_open()) {
            std::cerr << "[ERROR] Cannot create temp BMP: " << bmp_path << std::endl;
            return "";
        }
        f.write(reinterpret_cast<const char*>(image_data.data()), image_data.size());
    }

    std::cout << "  Temp BMP: " << bmp_path << " (" << image_data.size() << " bytes)" << std::endl;

    std::string result = perform_ocr(bmp_path);
    g_last_screenshot_path = bmp_path;
    std::remove(bmp_path.c_str());
    return result;
}
