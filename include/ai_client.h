#pragma once

#include <string>
#include <vector>
#include <functional>

struct AIResponse {
    bool success;
    std::string content;
    std::string error;
};

struct ChatMessage {
    std::string role;
    std::string content;
};

using StreamCallback = std::function<void(const std::string& /*delta*/)>;

// 新接口：直接传图像数据
AIResponse ask_vision_stream(const std::vector<unsigned char>& image_data,
                             const std::string& user_question,
                             StreamCallback on_delta);
