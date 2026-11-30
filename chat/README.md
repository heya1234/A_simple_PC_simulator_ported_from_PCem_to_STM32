# 开发过程对话记录

本目录保存本项目的 AI 开发过程记录（原始会话日志，已做最小脱敏）：

| 文件 | 内容 |
|---|---|
| `session.v4.jsonl.zstd` | 从零实现 PCem-M4 的完整 AI 对话：会话元数据、每轮工具调用/结果、代码修改、烧写与串口实测输出、问题定位过程（1,247,072 字节，3336 行 JSONL，zstd -19 压缩） |

解压查看：

```powershell
zstd -d chat/session.v4.jsonl.zstd
```

## 脱敏说明

为公开发布，仅替换了以下两类标识（其余内容保持原样）：

| 原内容 | 替换为 | 出现 |
|---|---|---|
| Windows 用户名（用户目录路径中出现） | `<user>` | 8 处 |
| fireDAP 调试器序列号 UID | `<probe-uid>` | 596 处 |

未发现密码、API 密钥、访问令牌、邮箱或其他个人身份信息；本地路径（工作区、DSH 安装路径）、
COM 口名称等保持原样。

记录中的模型与环境：**DeepSeek V4.1 Flash 1017**（`deepseek-flash`），运行于 **DeepSeek Harness（DSH）** 智能体环境。
