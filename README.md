# 屏幕感知 AI 学习助手

桌宠风格的截图 + AI 视觉问答工具。框选屏幕任意区域 → AI 直接理解图像 → 问 AI 关于这段内容的任何问题。

## 功能

- 桌面悬浮 🤖 图标，常驻不占空间
- `Ctrl+Shift+Z` 触发框选截图
- 选区荧光笔高亮 + 右侧弹出对话框
- 本地后端处理图像识别（支持 DeepSeek / Qwen 等视觉模型）
- 流式 AI 回复
- 可选开机自启（默认关闭）

## 架构

```
┌─────────────┐         ┌──────────────┐         ┌─────────────┐
│  C++ 客户端  │ ──HTTP─→│ Python 后端   │ ──API─→│ AI 服务商    │
│  (GUI)      │         │ (FastAPI)    │         │ (DeepSeek)  │
└─────────────┘         └──────────────┘         └─────────────┘
```

- **客户端**：截图 + 对话界面，发送图像 base64 到本地后端
- **后端**：接收图像，调用 AI 视觉 API，流式返回结果
- **AI 服务商**：DeepSeek / Qwen / OpenAI 等支持视觉的模型

## 环境

- Windows 11（Windows 10 1809+ 也可）
- Visual Studio 2019+ 或 MinGW-w64
- Python 3.8+ （运行后端）

## 构建客户端

```bash
# 一键脚本
build.bat

# 或手动
cmake -B build -S .
cmake --build build --config Release
```

构建产物：`build\Release\screen-ai-assistant.exe`

## 运行后端

```bash
cd backend
pip install -r requirements.txt
cp .env.example .env
# 编辑 .env 填入 API Key

python main.py
```

后端默认监听 `http://127.0.0.1:8000`

## 使用

1. 启动后端：`cd backend && python main.py`
2. 启动客户端：运行 `screen-ai-assistant.exe`
3. 屏幕角落出现 🤖 悬浮图标，可拖动
4. 按 `Ctrl+Shift+Z`，鼠标变成红色十字，按住左键框选要识别的区域
5. 选区被荧光黄高亮，右侧弹出对话框，输入问题按 Enter 或点"发送"
6. 右键 🤖 可触发"截图 / 退出"；右键聊天窗的小图标可"重新截图 / 关闭对话"

## 配置

客户端配置：`%AppData%\screen-ai-assistant\config.txt`

```
auto_start=0
icon_x=1481
icon_y=257
```

后端配置：`backend/.env`

```
DEEPSEEK_API_KEY=sk-xxxxx
DEEPSEEK_BASE_URL=https://api.deepseek.com
MODEL_NAME=deepseek-chat
```

支持的服务商：

| 服务商 | Base URL | 推荐模型 |
|---|---|---|
| DeepSeek | `https://api.deepseek.com` | `deepseek-chat` |
| Qwen | `https://dashscope.aliyuncs.com/compatible-mode/v1` | `qwen-vl-max` |
| OpenAI | `https://api.openai.com/v1` | `gpt-4o-mini` |

## FAQ

**截图错位？** 首次截图可能偏移，第二次自动修正。已在 `WinMain` 入口调用 `SetProcessDpiAwarenessContext` 处理。

**连接失败？** 确保后端已启动并监听 8000 端口。检查防火墙设置。

**后端报错？** 检查 `.env` 中的 API Key 是否正确，网络是否能访问 AI 服务商。

## 项目结构

```
screen-ai-assistant/
├── CMakeLists.txt
├── build.bat
├── backend/                    Python 后端
│   ├── main.py                FastAPI 服务
│   ├── requirements.txt
│   └── .env.example
├── include/
│   ├── ai_client.h            HTTP 客户端接口
│   ├── app_constants.h        UI 字体名、超时等常量
│   ├── json_util.h            JSON 字符串值提取
│   ├── screen_capture.h       截图 / 选区接口
│   └── secure_storage.h       DPAPI 加密接口
└── src/
    ├── ai_client.cpp          WinHTTP + SSE 流式解析 + Base64
    ├── json_util.cpp          字符串值提取（带转义和代理对）
    ├── main.cpp               主程序：GUI、状态机、事件循环
    ├── screen_capture.cpp     GDI 截图 + 选区覆盖层
    └── secure_storage.cpp     DPAPI 加解密
```

详细的实现笔记、踩坑记录见 [`NOTES.md`](NOTES.md)。
