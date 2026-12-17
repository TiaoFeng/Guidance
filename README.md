# Guidance

Guidance 是一个使用 C++ / Qt 6 编写的离线交互式词典兼日记软件。所有词条都以「关于 内容......」的形式组织，支持树形目录、富文本编辑、Markdown 源码与多种导出格式。

![Guidance 界面截图](screenshot.png)

## 主要功能

- 左侧「关于……」词条树按拼音排序，支持二级及嵌套词条；A–Z 快速索引；第二个列表按手动顺序排列。
- 右侧正文支持所见即所得编辑与 Markdown 源码切换，支持富文本和 Markdown 导出。
- 字体设置支持字体队列 fallback、中英文不同字体覆盖（英文字体覆盖）、字号和默认字体设置。
- 支持标题书签与导航窗格、高亮、文字颜色、上下标、列表、引用、任务列表、行内代码与代码块。
- 图片支持拖拽缩放、旋转、恢复长宽比、恢复默认尺寸、自动缩小超大图片；图片右键可打开图片或所在目录。
- 表格支持鼠标拖动列边界调整列宽，以及增删行列、合并单元格等操作。
- 剪贴板支持保留格式或纯文本复制粘贴；粘贴 Chromium HTML 时保留格式；默认保留格式与撤销历史步数可设置。
- 图片仅支持本地文件插入/拖放与已有素材；粘贴 HTML 时只把内嵌的 `data:` 图片保存到素材目录，远程（http/https）、协议相对与 `file://` 图片不会联网下载或读取本地文件，会被丢弃；素材使用引用管理，会话结束时清理未引用素材，Ctrl+Z 可恢复。
- 数据默认保存在 `~/.Guidance`，可在「文件」→「数据保存位置」切换为当前目录的 `./.Guidance` 或自定义目录；每次保存索引前会自动备份为 `diary.before-<时间戳>.json`（保留最近 5 份），索引损坏时可从备份恢复或从词条文件重建。注意备份内容仅限索引文件，不包含历史词条内容与素材；恢复备份时若其引用的词条文件已不存在，恢复会失败，请改用重建。恢复后自动保存只会清理本次会话加载过的词条文件，备份之后新建的词条文件不会被删除。
- 工具栏可拖动停靠和浮动，布局与界面样式自动保存；「视图」菜单可恢复默认布局、调整左右留白和光标样式。

## 常用快捷键

- 加粗/斜体/下划线：`Ctrl+B` / `Ctrl+I` / `Ctrl+U`
- 左对齐/居中/右对齐/两端对齐：`Ctrl+L` / `Ctrl+E` / `Ctrl+R` / `Ctrl+J`
- 单倍/1.5 倍/两倍行距：`Ctrl+1` / `Ctrl+5` / `Ctrl+2`
- 增加/减少缩进：`Ctrl+M` / `Ctrl+Shift+M`
- 标题 1–3：`Ctrl+Alt+1/2/3`；正文：`Ctrl+Shift+N`
- 字体选项：`Ctrl+D`
- 复制格式/粘贴格式：`Ctrl+Shift+C` / `Ctrl+Shift+V`
- 上标/下标：`Ctrl+Shift+=` / `Ctrl+=`
- 代码块：`Ctrl+Alt+C`；退出代码块：`Ctrl+Enter`
- 保存：`Ctrl+S`；新建词条：`Ctrl+N`；新建二级词条：`Ctrl+Alt+N`
- 缩放：`Ctrl+滚轮` 或 `Ctrl++` / `Ctrl+-`；恢复缩放：`Ctrl+0`
- Markdown 源码：`Ctrl+Alt+M`

## 构建与运行

需要 Qt 6（Widgets、Svg、PrintSupport）、ICU 和 CMake。

```bash
cmake -S Guidance -B build -G Ninja
cmake --build build
./build/Guidance
```

开发构建已在 Qt 6.10.3（MSVC 2022）上验证；`undohistory.h` 使用 Qt 私有头文件，升级 Qt 后需重新验证。调试构建可用 `-DGUIDANCE_BUILD_TESTS=ON` 构建并运行安全回归测试（`ctest --test-dir build`）。
