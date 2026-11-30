# 开发过程对话记录

本目录保存本项目的 AI 开发过程记录（原始会话日志，未删改）：

| 文件 | 内容 |
|---|---|
| `session.v4.jsonl.zstd` | 从零实现 PCem-M4 的完整 AI 对话：会话元数据、每轮工具调用/结果、代码修改、烧写与串口实测输出、问题定位过程（3,037,996 字节，3336 行 JSONL，zstd 压缩） |

解压查看：

```powershell
zstd -d chat/session.v4.jsonl.zstd
```

记录中的模型与环境：**DeepSeek V4.1 Flash 1017**（`deepseek-flash`），运行于 **DeepSeek Harness（DSH）** 智能体环境。
