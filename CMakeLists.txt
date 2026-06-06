cmake_minimum_required(VERSION 3.15)
project(ScreenAIAssistant VERSION 3.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(screen-ai-assistant
    src/main.cpp
    src/screen_capture.cpp
    src/ai_client.cpp
    src/json_util.cpp
    src/secure_storage.cpp
)

target_include_directories(screen-ai-assistant PRIVATE
    ${CMAKE_SOURCE_DIR}/include
)

target_compile_definitions(screen-ai-assistant PRIVATE
    UNICODE
    _UNICODE
)

target_link_libraries(screen-ai-assistant PRIVATE
    winhttp
    gdi32
    user32
    comctl32
    d2d1
    dwrite
    crypt32
)

if(MSVC)
    target_compile_options(screen-ai-assistant PRIVATE /utf-8)
    set_target_properties(screen-ai-assistant PROPERTIES
        LINK_FLAGS "/SUBSYSTEM:WINDOWS /ENTRY:WinMainCRTStartup"
    )
else()
    target_link_options(screen-ai-assistant PRIVATE -mwindows)
endif()
