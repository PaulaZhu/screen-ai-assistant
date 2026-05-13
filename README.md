# 屏幕感知 AI 学习助手

一个桌面宠物风格的屏幕截图 + OCR 文字识别 + AI 问答工具。

## 功能特点

- 🤖 **桌宠模式** — 悬浮机器人图标，不占屏幕空间
- 📸 **一键截图** — `Ctrl+Shift+Z` 框选任意屏幕区域
- ✨ **荧光笔高亮** — 选区半透明淡黄色高亮效果
- 🔍 **OCR 识别** — 自动提取选区内的文字
- 💬 **AI 对话** — 支持多轮问答，兼容 OpenAI / DeepSeek API
- 🎈 **气泡聊天** — 圆角窗口，可拖动调整位置
- ⚡ **流式输出** — AI 回复逐字显示，无需等待
- 🚀 **开机自启** — 首次配置后自动注册启动项

## 技术栈

| 技术 | 用途 |
|------|------|
| **C++17** | 核心语言 |
| **Win32 API (GDI/GDI+)** | GUI 渲染、窗口管理、屏幕捕获 |
| **WinHTTP** | HTTP 客户端（AI API 调用） |
| **Tesseract OCR** | 屏幕文字识别 |
| **RichEdit Control** | 富文本对话显示 |
| **CMake** | 构建系统 |

## 项目结构

```
screen-ai-assistant/
├── CMakeLists.txt          # 构建配置
├── build.bat               # 一键构建脚本
├── include/
│   ├── screen_capture.h    # 截图模块接口
│   ├── ocr.h              # OCR 模块接口
│   └── ai_client.h        # AI 客户端接口
└── src/
    ├── main.cpp           # 主程序：GUI、状态机、事件循环
    ├── screen_capture.cpp # 全屏/区域截图 + 选区选择器
    ├── ocr.cpp            # Tesseract OCR 封装
    └── ai_client.cpp      # OpenAI/DeepSeek API 调用
```

## 快速开始

### 环境依赖

1. **Visual Studio 2019+** 或 **MinGW-w64**（带 winhttp 支持）
2. **Tesseract OCR** — 从 [UB Mannheim](https://digi.bib.uni-mannheim.de/tesseract/) 安装到默认路径 `C:\Tesseract-OCR`
3. 一个 AI API Key（OpenAI 或 DeepSeek）

### 构建

```bash
# 使用构建脚本（推荐）
build.bat

# 或手动 CMake
mkdir build && cd build
cmake .. -DTESSERACT_DIR="C:\Tesseract-OCR"
cmake --build . --config Release
```

### 运行

```bash
# 首次运行会弹出设置窗口，填入 API 信息
build\Release\screen-ai-assistant.exe

# 或通过命令行指定参数
screen-ai-assistant.exe --api-key YOUR_KEY --api-base-url https://api.deepseek.com/v1 --model deepseek-chat
```

## 使用方法

1. 双击 exe → 屏幕出现悬浮🤖图标
2. 按 `Ctrl+Shift+Z` → 红色十字光标 → 框选区域
3. 选区被**荧光笔黄色高亮**，右侧弹出对话窗口
4. 输入问题，按 Enter 或点击 Send
5. 关闭对话窗口后回到悬浮图标状态

## 核心实现逻辑

### 状态机架构

程序采用两态设计：

```
         ┌───────────┐  Ctrl+Shift+Z  ┌───────────┐
         │   IDLE    │ ─────────────▶ │  ACTIVE   │
         │ (悬浮图标) │                │(高亮+聊天)│
         └───────────┘ ◀───────────── └───────────┘
                              关闭聊天/Close Chat
```

- **IDLE 状态**：仅显示一个 52x52 的圆形分层窗口（`WS_EX_LAYERED`），内绘手绘机器人图案。右键菜单提供 Capture / Exit。
- **ACTIVE 状态**：隐藏图标，创建三个窗口：
  1. **Highlight Overlay** — 半透明 overlay 窗口覆盖在选区上，绘制荧光笔效果
  2. **Chat Window** — 主聊天窗口（`WS_THICKFRAME` 可调大小），包含 RichEdit + Input + Send 按钮 + 左上角小机器人图标（用于拖动整个窗口）
  3. 所有窗口使用 `WS_EX_TOPMOST` 保持置顶

### 截图流程

```
Ctrl+Shift+Z
    ▼
select_screen_region()
    ├─ 创建全屏透明覆盖层（WS_POPUP, WS_EX_TRANSPARENT）
    ├─ WM_LBUTTONDOWN: 记录起点 g_sel_start
    ├─ WM_MOUSEMOVE: 实时绘制选区矩形（半透明遮罩 + 虚线边框）
    ├─ WM_LBUTTONUP: 记录终点 g_sel_end, 设置 g_sel_done = true
    └─ 返回 ScreenRect {x, y, width, height}
    ▼
capture_screen_region(x, y, w, h)
    ├─ CreateCompatibleDC() + CreateDIBSection() 创建内存 DC
    ├─ BitBltFromScreen() 从屏幕复制像素数据
    └─ 返回 std::vector<unsigned char> (原始 BMP 数据)
    ▼
perform_ocr_from_memory(bmp_data)
    ├─ 写入临时 BMP 文件
    ├─ 调用 tesseract.exe --psm 6 --oem 3 -l chi_sim+eng --dpi 300
    ├─ 读取输出 .txt 文件
    └─ 返回识别出的文本字符串
```

### AI 问答流程

```
submit_question()
    ▼
ask_openai_stream(api_key, base_url, model, ocr_text, question)
    ├─ escape_json_string() 处理 JSON 特殊字符转义
    ├─ 构建 OpenAI 兼容格式的 JSON Body:
    │   {
    │     "model": "deepseek-chat",
    │     "stream": true,
    │     "messages": [
    │       {"role":"system", "content":"..."},
    │       {"role":"user", "content":"{ocr}\n\nQuestion: {q}"}
    │     ],
    │     "max_tokens": 2048
    │   }
    ├─ WinHttpOpen(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY) // 自动检测代理
    ├─ WinHttpConnect() + WinHttpOpenRequest(POST, WINHTTP_FLAG_SECURE)
    ├─ 设置超时: DNS 20s / Connect 30s / Send 60s / Receive 120s
    ├─ WinHttpSendRequest() + WinHttpReceiveResponse()
    ├─ 解析 SSE 流式响应:
    │   ├─ 读取 data: 行
    │   ├─ 提取 "content" 字段增量文本
    │   └─ 通过回调函数 on_delta() 实时更新 UI
    └─ PostMessage(WM_USER+1) 回主线程显示最终结果
```

### GUI 绘制要点

- **机器人图标**：纯 GDI 手绘 — Ellipse（头/身体）、Polyline（天线）、Arc（微笑）、自定义颜色填充
- **荧光笔高亮**：Layered Window + DIB Section 像素级操作，alpha=38 的暖黄色半透明 + 金黄边框 RoundRect
- **红色十字光标**：`CreateIconIndirect()` 自定义 32x32 光标位图，中心黑点 + 四方向红线
- **RichEdit 消息格式化**：`CHARFORMAT2W` 控制字体/颜色/粗细，用户消息蓝色加粗，AI 回复深灰常规

## 开发中遇到的 C++ 问题与解决

### 1. Lambda 不能作为 WndProc（函数指针转换问题）

**问题**：多处需要子类化控件（Edit、Static 等），lambda 看似优雅但实际不行。

**技术限制**：
```cpp
// ❌ 错误：带捕获的 lambda 是闭包对象，不能转为函数指针
auto proc = [this](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
    // ...
};
SetWindowLongPtr(hwnd, GWLP_WNDPROC, (LONG_PTR)proc);  // 编译错误！

// ✅ 正确：不带捕获的 lambda 可以隐式转换为函数指针
static auto proc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
    // 但无法访问外部变量...
};
```

**根本原因**：
- 不带捕获的 lambda 可以隐式转换为函数指针 ✅
- 带捕获的 lambda 是闭包对象，包含 this 指针和数据成员，不能转为函数指针 ❌
- `SetWindowLongPtr(GWLP_WNDPROC)` 要求真正的函数指针（不是可调用对象）

**解决方案**：
```cpp
// 定义独立的静态全局回调函数 + 全局变量传递状态
static WNDPROC g_oldInputProc = nullptr;
static LRESULT CALLBACK InputEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
        submit_question();  // 使用全局函数
        return 0;
    }
    return CallWindowProc(g_oldInputProc, hwnd, msg, wParam, lParam);
}

// 在创建 Edit 控件后子类化
g_oldInputProc = (WNDPROC)SetWindowLongPtr(g_hwndInput, GWLP_WNDPROC, (LONG_PTR)InputEditProc);
```

**经验总结**：Win32 回调函数必须是无捕获的全局/静态函数，状态通过全局变量传递。这是 Windows API 的 C 风格设计决定的。

---

### 2. DPI 缩放导致截图错位（坐标系统问题）

**问题**：首次截图时坐标偏移，第二次才正常。

**原因分析**：
```cpp
// 未声明 DPI 感知时的行为
int screenW = GetSystemMetrics(SM_CXSCREEN);  // 返回 1536（已缩放）
int screenH = GetSystemMetrics(SM_CYSCREEN);  // 返回 864（已缩放）
// 但实际物理像素是 1920x1080！
// 导致 BitBlt 坐标与实际屏幕不匹配 → 截图错位
```

Windows DPI 虚拟化机制：
- 程序未声明 DPI 感知 → Windows 自动缩放所有坐标和尺寸
- `GetSystemMetrics()` 返回的是**逻辑像素**而非**物理像素**
- GDI 的 `BitBlt()` 使用**物理像素**坐标系
- 两者不一致导致偏移

**解决方案**：
```cpp
// 在 WinMain 入口处立即调用（必须在任何 Win32 API 调用之前）
SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

// 缓存 DPI 缩放比例用于后续坐标转换
UINT dpi = GetDpiForSystem();
float dpiScale = dpi / 96.0f;  // 96 DPI = 100% 缩放

// 将逻辑坐标转换为物理坐标
int physicalX = (int)(logicalX * dpiScale);
int physicalY = (int)(logicalY * dpiScale);
```

**关键技术点**：
- `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2`：支持多显示器不同 DPI（Windows 10 1703+）
- 必须在创建任何窗口前调用，否则无效
- 缓存 DPI 值避免频繁调用 `GetDpiForSystem()`（系统调用有开销）

---

### 3. Enter 键无法提交（消息循环与控件子类化）

**问题**：Edit 控件的 Enter 键默认行为是换行或发出"叮"声，不会触发提交。

**尝试过程**：

**方案 1**：在主窗口 `WM_COMMAND` 中处理 `EN_CHANGE`
```cpp
case WM_COMMAND:
    if (HIWORD(wParam) == EN_CHANGE && (HWND)lParam == g_hwndInput) {
        // 无法判断是否按了 Enter...
    }
```
❌ 无效：`EN_CHANGE` 在文本改变时就触发，无法区分是输入文字还是按 Enter

**方案 2**：使用 lambda 子类化 Edit 控件
```cpp
SetWindowLongPtr(g_hwndInput, GWLP_WNDPROC,
    (LONG_PTR)[this](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_KEYDOWN && w == VK_RETURN) submit_question();
        return CallWindowProc(g_oldProc, h, m, w, l);
    });
```
❌ 编译错误：**C++ 带捕获的 lambda 无法转换为函数指针**

**方案 3（最终方案）**：静态回调函数 + 全局变量
```cpp
// 全局状态变量
static HWND g_hwndInput = nullptr;
static WNDPROC g_oldInputProc = nullptr;

// 静态回调函数（无捕获，可作为函数指针）
static LRESULT CALLBACK InputEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
        submit_question();  // 调用全局函数
        return 0;  // 消息已处理，不再传递
    }
    if (msg == WM_CHAR && wParam == VK_RETURN) {
        return 0;  // 阻止"叮"声
    }
    // 其他消息交给原始 WndProc 处理
    return CallWindowProc(g_oldInputProc, hwnd, msg, wParam, lParam);
}

// 初始化时子类化
void init_input_control(HWND hwndInput) {
    g_hwndInput = hwndInput;
    g_oldInputProc = (WNDPROC)SetWindowLongPtr(
        hwndInput,
        GWLP_WNDPROC,
        (LONG_PTR)InputEditProc  // 静态函数指针 ✅
    );
}
```

✅ 成功：通过拦截 `WM_KEYDOWN`(VK_RETURN) 和 `WM_CHAR`(VK_RETURN) 实现提交并阻止默认行为

**核心知识点**：
- Windows 消息机制：`WM_KEYDOWN`（按键按下）→ `WM_CHAR`（字符输入）→ 默认处理（换行/叮声）
- 控件子类化（Subclassing）：替换控件的 `WndProc` 以自定义行为
- `CallWindowProc()`：将消息传递给原始处理函数，保持默认行为不变

---

### 4. WS_THICKFRAME 窗口底部控件被截断（窗口尺寸计算问题）

**问题**：聊天窗口使用 `WS_THICKFRAME`（可调大小），但输入框和 Send 按钮总是被截断一半。

**原因分析**：
```cpp
// 错误做法：直接用目标高度创建窗口
int chatH = 500;
HWND hChat = CreateWindowExA(..., chatH, ...);  // 外框高度=500

// 但 WS_THICKFRAME + WS_SYSMENU 的窗口有额外开销：
// - 标题栏高度：~30px
// - 边框宽度：上下左右各 ~8px
// 总开销约 36-46px！

// 实际客户区高度 = 500 - 46 = 454px
// 但代码按 500px 定位控件 → 底部控件超出客户区被截断
```

**解决方案**：
```cpp
// 正确做法：先定义目标客户区尺寸，再用 AdjustWindowRectEx 反算外框尺寸
const int clientW = 450;
const int clientH = 500;

RECT rect = {0, 0, clientW, clientH};
AdjustWindowRectEx(
    &rect,
    WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX,  // 窗口样式
    FALSE,                                         // 无菜单
    WS_EX_LAYERED                                  // 扩展样式
);

int winW = rect.right - rect.left;   // 例如：466
int winH = rect.bottom - rect.top;   // 例如：536

// 用计算后的外框尺寸创建窗口
HWND hChat = CreateWindowExA(WS_EX_LAYERED, ..., winW, winH, ...);

// 所有子控件基于客户区坐标定位（0~clientW, 0~clientH）
CreateWindowExA("EDIT", ..., 10, clientH - 40, clientW - 90, 30, ...);  // 输入框
CreateWindowExA("BUTTON", ..., clientW - 80, clientH - 42, 70, 34, ...);  // Send按钮
```

**关键技术点**：
- `AdjustWindowRectEx()`：根据窗口样式计算客户区到外框的转换
- 外框尺寸 = 客户区尺寸 + 标题栏 + 边框 + 其他装饰
- 所有子控件应基于**客户区坐标**定位，而非外框坐标

---

### 5. DwmExtendFrameIntoClientArea 导致白板（DWM 合成问题）

**问题**：为聊天窗口添加毛玻璃效果时调用 `DwmExtendFrameIntoClientArea(&margins={-1})`，结果整个窗口变成白色，所有子控件不可见。

**原因分析**：
```
┌─────────────────────────────┐
│  标准窗口结构：              │
│  ┌───────────────────────┐  │
│  │ 非客户区（标题栏边框）  │  │ ← DWM 渲染（毛玻璃效果）
│  ├───────────────────────┤  │
│  │ 客户区（子控件区域）   │  │ ← 应用程序自行渲染
│  └───────────────────────┘  │
└─────────────────────────────┘

调用 DwmExtendFrameIntoClientArea({-1}) 后：
┌─────────────────────────────┐
│  整个窗口都变成非客户区       │
│  ┌───────────────────────┐  │
│  │ DWM 渲染层（覆盖一切）  │  │ ← 子控件被遮挡！
│  │ 白色背景（无内容时）    │  │
│  └───────────────────────┘  │
└─────────────────────────────┘
```

**原理**：`DwmExtendFrameIntoClientArea` 将非客户区的 DWM 渲染扩展到整个客户区，覆盖了应用程序绘制的子控件。

**解决方案**：
```cpp
// 移除 DWM 调用，改用标准窗口样式
HWND hChat = CreateWindowExA(
    0,                          // 不使用 WS_EX_LAYERED
    "SAIChat",                  // 自定义窗口类
    ...,
    WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,  // 标准样式
    ...
);

// 使用系统标准背景色
WNDCLASSEX wc = {};
wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);  // 系统窗口背景色
RegisterClassExA(&wc);
```

✅ 结果：简洁的标准窗口风格，子控件正常显示

**替代方案**（如果确实需要毛玻璃）：
```cpp
// 使用 MARGINS 结构精确控制扩展范围
MARGINS margins = {0, 0, 30, 0};  // 只扩展顶部 30px（标题栏区域）
DwmExtendFrameIntoClientArea(hwnd, &margins);

// 或者使用 Windows 11 的 Mica 效果（需要 Windows 11 22H2+）
DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_MAINWINDOW;
DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
```

---

### 6. HTTP 12002 超时错误（网络编程与重试机制）

**现象**：调用 DeepSeek API 时返回 `ERROR_INTERNET_TIMEOUT` (12002)。

**排查过程**：

**步骤 1**：检查网络连通性
```bash
curl https://api.deepseek.com
# 返回 {"error":{"message":"Authentication Fails"...}}
# 说明网络通，服务器可达
```

**步骤 2**：检查 Debug 信息
```
[Debug] URL=https://api.openai.com/v1 Model=gpt-4o-mini Key=sk-f5737***
```
发现问题：请求发到了 `api.openai.com`（旧配置残留！）而不是 `api.deepseek.com`

**步骤 3**：分析根因
- 配置文件保存了首次设置时的 OpenAI 默认 URL 和模型名
- 用户后来改为 DeepSeek，但程序读取了旧缓存
- DeepSeek 服务器在国内访问延迟较高，默认超时时间不够

**解决方案**：

**优化 1**：自动检测代理
```cpp
// 从 WINHTTP_ACCESS_TYPE_DEFAULT_PROXY 改为自动检测
HINTERNET hSession = WinHttpOpen(
    L"ScreenAIAssistant/5.0",
    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,  // 自动检测系统代理/PAC
    WINHTTP_NO_PROXY_NAME,
    WINHTTP_NO_PROXY_BYPASS,
    0
);
```

**优化 2**：增大超时时间
```cpp
int timeouts[] = {
    20000,   // DNS 解析：20秒
    30000,   // 连接建立：30秒
    60000,   // 发送数据：60秒
    120000   // 接收响应：120秒（DeepSeek 可能很慢）
};
WinHttpSetOption(hRequest, WINHTTP_OPTION_RESOLVE_TIMEOUT, &timeouts[0], sizeof(int));
WinHttpSetOption(hRequest, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeouts[1], sizeof(int));
WinHttpSetOption(hRequest, WINHTTP_OPTION_SEND_TIMEOUT, &timeouts[2], sizeof(int));
WinHttpSetOption(hRequest, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeouts[3], sizeof(int));
```

**优化 3**：添加自动重试机制
```cpp
int maxRetries = 2;
AIResponse resp;
for (int attempt = 0; attempt <= maxRetries; attempt++) {
    resp = do_http_request(hConnect, path, api_key, json_body);

    if (resp.success || attempt == maxRetries) break;

    // 只对网络超时/连接失败进行重试
    bool shouldRetry = resp.error.find("12002") != std::string::npos ||
                       resp.error.find("timeout") != std::string::npos ||
                       resp.error.find("12029") != std::string::npos;

    if (!shouldRetry) break;  // 其他错误（如 400/401）不重试

    Sleep(2000 * (attempt + 1));  // 递增间隔：2秒、4秒
}
```

**优化 4**：增强错误信息
```cpp
if (!resp.success && !resp.error.empty()) {
    // 映射错误码为人类可读提示
    if (err == 12002) errMsg = "Connection timed out - check your network/proxy for api.deepseek.com";
    else if (err == 12029) errMsg = "Cannot connect to API server - check base URL";
    else if (err == 12037) errMsg = "SSL/TLS certificate error - try checking system time";

    // 追加调试信息便于排查
    resp.error += "\n[Debug] URL=" + api_base_url +
                  " Model=" + model +
                  " Key=" + (api_key.size() > 8 ? api_key.substr(0, 8) + "***" : "(empty)");
}
```

**网络编程要点**：
- WinHTTP 的超时设置是针对每个操作的（DNS/Connect/Send/Receive 分开控制）
- `WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY` 会读取 IE/系统代理设置
- 重试机制应区分**可重试错误**（网络超时）和**不可重试错误**（参数错误/认证失败）
- 日志脱敏：API Key 只显示前 8 位 + 星号

---

### 7. HTTP 400 "plain http request was sent to https port"（SSL/TLS 配置问题）

**现象**：调用 HTTPS API 时返回 400 错误，提示"The plain http request was sent to https port"。

**原因分析**：
```cpp
// ai_client.cpp 第 390-392 行（修复前）
HINTERNET hRequest = WinHttpOpenRequest(
    hConnect,
    L"POST",
    path.c_str(),
    NULL,
    WINHTTP_DEFAULT_ACCEPT_TYPES,
    WINHTTP_NO_ADDITIONAL_HEADERS,
    0  // ❌ 这里应该是 WINHTTP_FLAG_SECURE
);
```

虽然 `create_http_connection()` 中设置了端口为 `INTERNET_DEFAULT_HTTPS_PORT`（443），但 `WinHttpOpenRequest` 的最后一个参数控制是否使用 SSL/TLS 加密：
- `0`：发送明文 HTTP 请求
- `WINHTTP_FLAG_SECURE`：发送加密 HTTPS 请求

当明文 HTTP 请求发送到 443 端口时，服务器返回 400 错误。

**解决方案**：
```cpp
HINTERNET hRequest = WinHttpOpenRequest(
    hConnect,
    L"POST",
    path.c_str(),
    NULL,
    WINHTTP_DEFAULT_ACCEPT_TYPES,
    WINHTTP_NO_ADDITIONAL_HEADERS,
    WINHTTP_FLAG_SECURE  // ✅ 强制使用 SSL/TLS
);
```

**HTTPS 工作流程**：
```
客户端                                    服务器
  │                                         │
  │  ─── TCP SYN (port 443) ──────────────▶ │
  │  ◀── TCP SYN+ACK ─────────────────────  │
  │  ─── TCP ACK ─────────────────────────▶ │
  │                                         │
  │  ─── TLS ClientHello ─────────────────▶ │
  │  ◀── TLS ServerHello + Certificate ───  │
  │  ─── TLS KeyExchange ─────────────────▶ │
  │  ◀── TLS Finished ─────────────────────  │
  │  ─── TLS ChangeCipherSpec ────────────▶ │
  │                                         │
  │  ─── HTTP POST (encrypted) ────────────▶ │  ✅ 正常
  │  ◀── HTTP 200 Response (encrypted) ────  │
  │                                         │

如果缺少 WINHTTP_FLAG_SECURE：
  │  ─── HTTP POST (plaintext) ────────────▶ │  ❌ 服务器拒绝
  │  ◀── HTTP 400 Bad Request ─────────────  │     "plain http request sent to https port"
```

**关键点**：
- HTTPS = HTTP over TLS（在 TCP 之上再加密一层）
- 端口 443 只是约定，真正启用加密靠 `WINHTTP_FLAG_SECURE` 标志
- WinHTTP 需要显式声明使用安全连接，不会根据端口号自动判断

---

### 8. 控制台黑框问题（子系统配置）

**问题**：每次运行 exe 都弹出一个 PowerShell/Console 黑框窗口，需手动最小化。

**原因**：CMake 默认生成控制台子系统程序（`/SUBSYSTEM:CONSOLE`），入口点为 `main()`。

**解决方案**：
```cmake
# CMakeLists.txt
if(MSVC)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /SUBSYSTEM:WINDOWS /ENTRY:WinMainCRTStartup")
elseif(MINGW)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -mwindows")
endif()
```

**技术细节**：
- `/SUBSYSTEM:WINDOWS`：告诉 OS 这是 GUI 程序，不分配控制台窗口
- `/ENTRY:WinMainCRTStartup`：使用 GUI 入口点（而非 Console 的 `mainCRTStartup`）
- `-mwindows`（MinGW）：等价于上述两个选项
- 程序入口从 `main()` 变为 `WinMain(HINSTANCE, HINSTANCE, LPSTR, int)`

**对比**：
| 特性 | CONSOLE | WINDOWS |
|------|---------|---------|
| 入口函数 | `main()` | `WinMain()` |
| 控制台窗口 | ✅ 有 | ❌ 无 |
| 适用场景 | CLI 工具 | GUI 应用 |
| 可用 `printf` | ✅ | ❌（需用 `OutputDebugString` 或日志文件）|

---

### 9. 首次设置对话框卡死（模态对话框与消息循环）

**问题**：用 `"Static"` 类名创建模态对话框，Start 按钮和关闭按钮都无反应。

**原因分析**：

**尝试 1**：使用 `"Static"` 作为父窗口
```cpp
HWND hSetup = CreateWindowExA(0, "Static", "Setup", ...);
CreateWindowExA("BUTTON", "Start", ..., hSetup, IDOK, ...);
CreateWindowExA("BUTTON", "Cancel", ..., hSetup, IDCANCEL, ...);

MSG msg;
while (GetMessage(&msg, NULL, 0, 0)) {
    if (msg.message == WM_COMMAND && msg.wParam == IDOK) {
        // 保存配置...
        break;  // 退出消息循环
    }
    TranslateMessage(&msg);
    DispatchMessage(&msg);  // ❌ 消息已被消费，上面的检查永远为 false
}
```

**问题根源**：
1. `"Static"` 是 Windows 内置控件类，不支持作为父窗口处理子控件的 `WM_COMMAND` 通知
2. `DispatchMessage()` 会将消息发送给目标窗口的 `WndProc` 处理
3. 在 `DispatchMessage` 之后检查 `msg.message` 已经太晚（消息已被消费）

**解决方案**：注册自定义窗口类
```cpp
// 注册自定义窗口类
WNDCLASSEX setupClass = {};
setupClass.cbSize = sizeof(WNDCLASSEX);
setupClass.lpfnWndProc = SetupWndProc;  // 自定义窗口过程
setupClass.lpszClassName = "SAISetup";
setupClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
RegisterClassExA(&setupClass);

// 在自定义 WndProc 中直接处理命令
LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDOK:
            save_config_from_dialog(hwnd);
            DestroyWindow(hwnd);
            setupDone = true;  // 设置退出标志
            return 0;
        case IDCANCEL:
            DestroyWindow(hwnd);
            setupDone = true;
            PostQuitMessage(0);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        setupDone = true;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

// 消息循环检查标志
MSG msg;
while (!setupDone && GetMessage(&msg, NULL, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessage(&msg);
}
```

**核心概念**：
- **模态对话框**：阻塞父窗口直到对话框关闭
- **消息循环**：`GetMessage → TranslateMessage → DispatchMessage` 的经典模式
- **WndProc**：窗口过程函数，接收并处理发送给该窗口的所有消息
- **WM_COMMAND**：子控件（按钮、菜单等）通知父窗口的事件消息
- **自定义窗口类**：通过 `RegisterClassExA` 注册，可以完全控制窗口行为

---

### 10. vcpkg 安装失败（依赖管理策略）

**问题**：项目最初依赖 vcpkg 管理 Tesseract，但国内网络环境无法下载 vcpkg 包。

**错误信息**：
```
vcpkg install tesseract:x64-windows
error: Failed to download package from https://github.com/...
Connection timed out after 30000ms
```

**解决思路演变**：

**方案 1**：使用国内镜像源
```bash
set VCPKG_MIRROR=https://mirrors.tuna.tsinghua.edu.cn/vcpkg
vcpkg install tesseract:x64-windows
```
❌ 仍然失败：Tesseract 依赖众多第三方库（leptonic、libtiff、libpng 等），下载链路过长

**方案 2**：预编译二进制包
```bash
vcpkg export tesseract:x64-windows --zip
```
❌ 需要先成功安装才能导出，死循环

**方案 3（最终方案）**：放弃 vcpkg，改用官方 Installer
```batch
@echo off
REM install-tesseract.bat
echo Downloading Tesseract installer...
powershell -Command "Invoke-WebRequest -Uri 'https://digi.bib.uni-mannheim.de/tesseract/tesseract-ocr-w64-setup-5.3.3.20231005.exe' -OutFile 'tesseract-installer.exe'"

echo Installing Tesseract...
start /wait tesseract-installer.exe /S /D=C:\Tesseract-OCR

echo Verifying installation...
if exist C:\Tesseract-OCR\tesseract.exe (
    echo SUCCESS: Tesseract installed at C:\Tesseract-OCR
) else (
    echo ERROR: Installation failed
)

del tesseract-installer.exe
```

运行时通过 `CreateProcess()` 调用 Tesseract CLI：
```cpp
std::string cmdline = "\"C:\\Tesseract-OCR\\tesseract.exe\" \"" +
                      image_path + "\" \"" + output_path +
                      "\" --psm 6 --oem 3 -l chi_sim+eng --dpi 300";

STARTUPINFOA si = {};
si.cb = sizeof(si);
PROCESS_INFORMATION pi = {};

BOOL ok = CreateProcessA(NULL, &cmdline[0], NULL, NULL, TRUE,
                         CREATE_NO_WINDOW, NULL, NULL, &si, &pi);

if (ok) {
    WaitForSingleObject(pi.hProcess, 60000);  // 等待最多60秒
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
```

**优势**：
- ✅ 安装简单，双击即可完成
- ✅ 不需要编译 Tesseract 源码
- ✅ 包含中文语言包（chi_sim）
- ✅ 运行时动态调用，不需要链接库

**架构决策**：从编译期依赖（link library）改为运行时依赖（CLI invocation），降低了集成复杂度。

---

## 配置说明

配置文件位于 `%AppData%\screen-ai-assistant\config.txt`：

```
api_key=sk-your-api-key-here
api_base_url=https://api.deepseek.com/v1
model=deepseek-chat
icon_x=1481
icon_y=257
```

### 支持的 API 服务商

| 服务商 | Base URL | 推荐模型 |
|--------|----------|----------|
| DeepSeek | `https://api.deepseek.com/v1` | `deepseek-chat` |
| OpenAI | `https://api.openai.com/v1` | `gpt-4o-mini` |

## 常见问题 FAQ

### Q: 截图错位？
**A**: 首次截图可能出现坐标偏移，第二次会自动修正。这是 Windows DPI 缩放导致的初始化问题。已在 `WinMain` 入口处调用 `SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)` 解决。

### Q: Enter 键无法提交？
**A**: 已通过子类化 Edit 控件解决。如果仍有问题，请点击 Send 按钮。详见[问题 #3](#3-enter-键无法提交消息循环与控件子类化)。

### Q: HTTP 400 错误？
**A**: 检查 API Base URL 是否正确（必须以 `/v1` 结尾），确认 API Key 有效。详见[问题 #7](#7-http-400-plain-http-request-was-sent-to-https-portssltls-配置问题)。

### Q: 连接超时？
**A**: DeepSeek 服务器在国内访问较慢，已设置 120 秒超时和自动重试机制。如频繁超时，请检查网络代理设置。详见[问题 #6](#6-http-12002-超时错误网络编程与重试机制)。

### Q: 如何更换 API 服务商？
**A**: 编辑 `%AppData%\screen-ai-assistant\config.txt`，修改 `api_base_url` 和 `model` 字段，重启程序生效。
