# MoRead 阅读扩展 SDK 2

本目录与 Windows 便携包中的 `moread_sdk.exe` 配套。每个扩展是一份 UTF-8 JSON 清单。宿主提供 12 种操作，只有读者主动调用时才执行。没有常驻脚本、网络请求、原生 DLL、任意路径写入、密码、完整书库或全文访问接口。

## 快速开始

在便携包根目录运行以下 PowerShell 命令。源码构建时，命令行工具位于构建目录，示例与 SDK 位于项目目录。

```powershell
.\moread_sdk.exe new lab.notes .\lab.notes.moread.json
.\moread_sdk.exe check .\lab.notes.moread.json
.\moread_sdk.exe preview .\examples\field-notes.moread.json citation .\sdk\example-input.json
```

- `new` 仅创建新文件，拒绝覆盖。输出扩展名为 `.moread.json`。
- `check` 与阅读器安装时共用校验器，返回清单摘要和权限。成功退出码 0，参数或文件错误 2，写标准输出失败 3。机器输出为 UTF-8 JSON。
- `preview` 用可选 JSON 对象中的假数据展开一个操作。缺省使用内置示例。返回 `executed: false`，不会安装、打开文档、复制或写出摘录。真实可用性还取决于当前选区、文档复制权限、排版和格式。不要往样例中填入密码或私人资料。
- 在阅读器按 Ctrl+Shift+P，选择安装本地扩展，核对名称、来源、版本、操作和权限。重新安装同一扩展标识会替换该项。禁用或移除后其操作不再可用。请保留自己的清单源文件。

## 清单约定

以 [阅读核对工具](../examples/field-notes.moread.json) 为完整示例。可在编辑器中为文件关联 [JSON Schema](commands-2.schema.json)（Draft 2020-12）。请在编辑器配置里关联，清单内不可增加 `$schema`。Schema 提供结构提示，命令行工具还会核对变量、操作标识、权限集合、CSS 可用性及 Qt 字符串长度。

- 清单最多 1 MiB，`schema` 固定为 `moread/commands-2`。标识 `id` 使用 2 至 64 个小写英文字母、数字、点、下划线或短横线，首字符为字母。保留前缀 `moread.`，禁止连续两个点。
- `name` 最多 48 字，`version` 使用三段数字，每段最多五位，允许短横线加预发布标签。可选 `author` 与 `description` 分别最多 100、256 字。安装时启用，宿主维护 `enabled`。
- `actions` 包含 1 至 48 个操作。每个操作必填 `id`、`label` 和 `type`。同一扩展内的操作标识唯一，长度不超过 40，以小写字母开头，仅使用小写字母、数字、短横线和下划线。操作名称最多 64 字。持久引用使用 `扩展标识/操作标识`，更新时可以调整顺序。
- 可选 `layout` 为 `flow` 或 `fixed`。可选 `formats` 是 1 至 32 个不重复的大写格式标签，如 `["PDF","EPUB"]`。它们取自阅读器显示的格式名。多个条件须同时满足。
- `permissions` 必须与所有操作和模板实际需要的权限并集相符。没有权限也要给出空数组。多报、漏报、重复或未知权限都会使安装失败。

| 操作 | 参数及效果 | 操作本身要求的权限 |
| --- | --- | --- |
| show | template，在窗口显示纯文本 | 无 |
| copy | template，复制到剪贴板 | clipboard.write |
| export | template，由宿主导出 Markdown 摘录 | export.write |
| note | template，可选 color，在选文添加笔记 | annotations.write、selection.read |
| highlight、underline | 可选 color，给选文高亮或加下划线 | annotations.write、selection.read |
| glossary | entries，本地词条与解释的映射，忽略大小写精确查找 | selection.read |
| lookup | 用离线词典查询选文，限 128 字 | reader.lookup、selection.read |
| search | template，整理空白后在本书搜索，限 512 字 | reader.search |
| bookmark | 仅在本页没有书签时添加 | reader.bookmark |
| inspect | 打开文档检查，由用户决定后续操作 | reader.inspect |
| style | css，切换可重排书籍的临时样式 | style.apply |

`template` 为 1 至 8192 字的纯文本，变量形如 `{{title}}`，只展开一遍。选文中的双花括号按原文保留。变量展开后最多 2 Mi 个 UTF-16 代码单元，空结果会被拒绝。颜色支持 yellow、green、blue、pink，也可填写六位十六进制 RGB 值，例如 `"color": "#037A8F"`。词表最多 5000 项，键最多 128 字，值最多 4096 字。样式最多 32768 字，读取时由宿主筛选允许的排版规则。

| 变量 | 取值 | 额外权限 |
| --- | --- | --- |
| selection、quote | 选文，quote 给第二行起的每一行加 Markdown 引用前缀 | selection.read |
| title、author、publisher、isbn、doi、year、journal | 书目和文献信息，缺失时为空 | metadata.read |
| chapter、page、format | 章节、从 1 开始的页码和格式 | metadata.read |
| date | 本地日期，YYYY-MM-DD | 无 |

旧版 `moread/commands-1` 仍可安装，命令行预览使用从 0 开始的操作序号。迁移时更新 schema、补齐每个操作的 id 和必填参数，列出权限并移除无关字段。lookup、search、bookmark、inspect 需要第二版。
