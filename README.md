# Guidance

Guidance 是一个使用 C++ / Qt 6 编写的离线交互式词典兼日记软件。所有词条都以「关于 内容......」的形式组织，支持树形目录、富文本编辑、Markdown 源码与多种导出格式。

![Guidance 界面截图](screenshot.png)

## 主要功能

- 左侧「关于……」词条树按拼音排序，支持二级及嵌套词条；A–Z 快速索引；第二个列表按手动顺序排列。
- 右侧正文支持所见即所得编辑与 Markdown 源码切换，支持富文本和 Markdown 导出；源码模式下查找、替换与状态栏仍可用。
- 字体设置支持字体队列 fallback、中英文不同字体覆盖（英文字体覆盖）、字号和默认字体设置；列表编号/项目符号的字体与缩进会随当前格式自动对齐。
- 支持标题书签与导航窗格、高亮、文字颜色、上下标、列表、引用、任务列表、行内代码与代码块；高亮与文字颜色按钮带预设调色板，可再次点击切换或从菜单清除；代码中的中文与全角字符按两个等宽字符格对齐（运行时计算，不写入保存文件）。
- 文档缩放会同时缩放正文、显式字号、标题、列表与图片，仅影响显示，不改变保存尺寸。
- 图片支持拖动移动、拖拽缩放（右侧、底部、右下角手柄）、旋转、恢复长宽比、恢复默认尺寸、自动缩小超大图片；按 Enter 或使用右键菜单可在图片后插入新段落，图片段落行距会自动收紧并在删除图片后恢复；图片右键可打开图片或所在目录。
- 表格支持鼠标拖动列边界调整列宽，以及增删行列、合并单元格等操作；窗口变窄时表格仅在显示时压缩，保存与导出的仍是原列宽，变宽后自动恢复且不触发保存。打印/PDF 导出时超出页面宽度的表格与图片会按页面宽度适配，不改变文档保存尺寸。
- 剪贴板支持保留格式或纯文本复制粘贴；粘贴 Chromium HTML 时保留格式；默认保留格式与撤销历史步数可设置。
- 图片仅支持本地文件插入/拖放与已有素材；粘贴 HTML 时只把内嵌的 `data:` 图片保存到素材目录（单次最多转换 20 张，超出部分会被丢弃；若在「视图」中关闭该选项，内嵌图片同样会被丢弃），远程（http/https）、协议相对与 `file://` 图片不会联网下载或读取本地文件，会被丢弃，粘贴时丢弃的图片数量会在状态栏提示；素材使用引用管理，会话结束时清理未引用素材，Ctrl+Z 可恢复。导出时会把无法解析的图片（不在素材目录中、经符号链接指向外部、过大或无法解码）剔除并提示；Markdown 源码中含空格或括号的素材名以尖括号目的地保存（如 `](<assets/a b.png>)`），重新打开自动还原。
- 数据默认保存在 `~/.Guidance`，可在「文件」→「数据保存位置」切换为当前目录的 `./.Guidance` 或自定义目录；首次保存索引时及之后至少间隔 10 分钟会自动备份为 `diary.before-<时间戳>.json`（保留最近 5 份），索引损坏时可从备份恢复或从词条文件重建。注意备份内容仅限索引文件，不包含历史词条内容与素材；恢复备份时若其引用的词条文件已不存在，恢复会失败，请改用重建。恢复后自动保存只会清理本次会话加载过的词条文件，备份之后新建的词条文件不会被删除。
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

需要 Qt 6.10.3（Widgets、Svg、PrintSupport、GuiPrivate）、ICU 和 CMake。

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DGUIDANCE_BUILD_TESTS=ON \
      -DCMAKE_PREFIX_PATH="<Qt prefix>;<ICU prefix>"
cmake --build build
ctest --test-dir build --output-on-failure
./build/Guidance
```

开发构建已在 Qt 6.10.3（MSVC 2022）上验证；`src/core/undohistory.cpp` 使用 Qt 私有头文件，升级 Qt 后需重新验证。`-DGUIDANCE_BUILD_TESTS=ON` 构建回归测试 `guidance_tests`（162 个测试槽，按领域拆分，并要求 `:/icons`、`:/media` 资源链接成功；完整基线见 `docs/development.md`）。符号链接测试默认在无权限环境中按环境跳过；设置 `GUIDANCE_REQUIRE_SYMLINK_TESTS=1` 后建链失败直接失败（Windows 可先尝试开发者模式下的非提权建链，CI 的 Windows/Linux 测试步骤均开启严格模式），部分 Unix 权限用例在 Windows 上跳过。

GitHub Actions 按同一组命令运行 Windows 与 Linux 的 Release 构建和测试（`.github/workflows/ci.yml` → `.github/workflows/build.yml`）。向 `origin` 推送 `v*` 标签会触发 `.github/workflows/release.yml`，打包并发布 Windows 便携 ZIP、Linux AppImage 与 tar.gz 到 GitHub Releases；也可在 Actions 页面手动运行 `Release` 且不勾选 `publish`，只下载打包产物做验证。Windows/Linux 的打包逻辑分别在 `packaging/package-windows.ps1` 与 `packaging/package-linux.sh` 中（workflow 只传参调用），Windows 便携 ZIP 在干净暂存目录里重新部署 Qt 并附带 ICU 与 MSVC CRT，不含测试程序与 PDB。

## 源码结构

- `src/app/`：`main.cpp` 启动与 `Diary` 主窗口（`diary_window.*`）。
- `src/core/`：Markdown/富文本读写、图片处理、路径与 URL 策略、偏好设置、CJK 纯度量与撤销栈裁剪；不依赖 UI。
- `src/storage/`：`DiaryStore` 索引/备份/恢复与素材引用清理。
- `src/ui/`：`WritingPage` / `Editor` / `Office` / `Formatting` / 词条树，及应用侧源码高亮子类 `guidance_highlighter.*`。
- `guidance_core` 静态库被主程序与测试共用（vendored qmarkdowntextedit 源码只编译一次）；本地补丁与升级步骤见 `third_party/qmarkdowntextedit/PATCHES.md`，模块、构建、分支与上游分叉说明见 `docs/development.md`、`docs/upstream.md`。
