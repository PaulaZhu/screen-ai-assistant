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

AIResponse ask_openai(const std::string& api_key,
                      const std::string& api_base_url,
                      const std::string& model,
                      const std::string& screen_text,
                      const std::string& user_question,
                      const std::vector<ChatMessage>& conversation_history = {});

AIResponse ask_openai_stream(const std::string& api_key,
                             const std::string& api_base_url,
                             const std::string& model,
                             const std::string& screen_text,
                             const std::string& user_question,
                             StreamCallback on_delta,
                             const std::vector<ChatMessage>& conversation_history = {});
