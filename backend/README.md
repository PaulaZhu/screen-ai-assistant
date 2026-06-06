# CodeMate Backend

Phase 0b/1 后端服务。当前只暴露 `POST /api/v1/vision`（非流式视觉问答）。

## 启动

前置：项目根 `.env` 已含 `DASHSCOPE_API_KEY=...`，根目录已有 `.venv`。

```bash
# 在项目根目录执行
cd backend
../.venv/Scripts/python.exe -m uvicorn app.main:app --reload --port 8000
```

启动成功后：
- 服务监听 http://127.0.0.1:8000
- 自动文档（可直接试调接口）：http://127.0.0.1:8000/docs
- OpenAPI JSON：http://127.0.0.1:8000/openapi.json

## 自检

```bash
# 健康检查
curl http://127.0.0.1:8000/api/v1/health

# 应返回: {"status":"ok","service":"codemate-backend"}
```

## 项目结构

```
backend/
├── app/
│   ├── main.py           FastAPI 入口 + 应用工厂
│   ├── config.py         读 .env，单例 Settings
│   ├── deps.py           依赖注入工厂（LLM 客户端等）
│   ├── schemas.py        对外 Pydantic 模型（请求/响应）
│   ├── errors.py         错误分类 + 异常处理器
│   ├── llm.py            Qwen 调用封装 + 上游异常翻译
│   └── routers/
│       └── vision.py     /api/v1/vision、/api/v1/health
├── tests/                pytest（Phase 1 添加）
└── requirements.txt
```

## 接口

### POST /api/v1/vision

请求体：
```json
{
  "image_base64": "iVBORw0KGgoAAAANSUhEUgAA...",
  "question": "这段代码有什么 bug？",
  "image_mime": "image/png"
}
```

响应（200）：
```json
{
  "answer": "...",
  "input_tokens": 1234,
  "output_tokens": 256,
  "model": "qwen-vl-plus-latest"
}
```

错误响应（统一形态，按 `error.code` 分发）：
```json
{
  "error": {
    "code": "upstream_auth",      // 见 errors.py ErrorKind
    "category": "upstream",        // invalid / upstream / internal
    "message": "上游服务鉴权失败，请检查 API key"
  }
}
```

错误码速查：

| code | HTTP | 含义 | 排查方向 |
|---|---|---|---|
| `invalid_input` | 400 | 客户端参数错（如 base64 不合法） | 检查客户端编码 |
| `upstream_auth` | 401 | Qwen 拒绝 API key | 检查 .env 里的 key |
| `upstream_rate` | 429 | Qwen 限流 | 等一下重试 |
| `upstream_timeout` | 504 | Qwen 响应超时 | 网络慢或模型慢 |
| `upstream_net` | 502 | 无法连接 Qwen | 网络问题 |
| `upstream_error` | 502 | Qwen 返回 5xx | 上游服务问题 |
| `internal` | 500 | 我们的 bug | 看后端日志 |
