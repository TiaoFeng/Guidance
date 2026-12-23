# Guidance

[![Latest Release](https://img.shields.io/github/v/release/TiaoFeng/Guidance)](https://github.com/TiaoFeng/Guidance/releases/latest)
[![License: BSD 3-Clause](https://img.shields.io/badge/License-BSD_3--Clause-yellow.svg)](LICENSE)

Guidance 是一个使用 C++ / Qt 6 编写的离线文本编辑软件。一级是活页本，二级是文档；支持挂载本地 Markdown 文档原地编辑与只读公式预览、富文本编辑、源码切换和多种导出格式。

![Guidance 界面截图](screenshot.png)

## 特性

- **完全离线**：词条、素材与偏好设置全部保存在本地，不依赖在线服务，也不会联网下载远程图片。
- **活页本与文档**：左侧按拼音排序活页本并支持 A–Z 索引，右侧按手动顺序排列文档；支持挂载本地 Markdown 文档原地读写与后台离线公式预览。
- **双模式编辑**：所见即所得富文本与 Markdown 源码随时切换，源码模式下查找、替换与状态栏仍可用；源码模式复用格式/插入工具栏（粗体、斜体、删除线、链接、标题、列表、引用、代码、表格、图片等），不再显示独立的第三行工具栏。外部挂载 Markdown 的源码模式中，光标位于公式内时可打开带实时预览的公式编辑对话框；可编辑源码模式中光标位于表格内时可打开表格编辑器（含多余于表头单元格的表格会提示先在源码整理）。
- **丰富的排版能力**：字体队列与中英文覆盖、标题、列表、任务列表、引用、代码块、行内代码、高亮与文字颜色；代码中的中文和全角字符按两个等宽字符格对齐。
- **图片与表格**：图片支持移动、缩放、旋转和素材管理；表格支持列宽拖动、增删行列与合并单元格，显示适配不改变保存尺寸。
- **多种导出与打印**：支持 HTML、ODT、PDF、Markdown 与纯文本导出，打印/打印预览会自动适配超宽表格和图片；PDF 导出可设置页面大小（A3/A4/A5/自定义及方向），挂载 Markdown 还可在导出时独立覆盖正文/等宽字体、正文字号（px）和行高，并修复 Qt PDF 可变字体混用字重时的异常的加粗问题；可变字体的粗体在 PDF 中以矢量描边呈现（可能不可选中/搜索），需要保留可选文本时可选用静态导出字体。
- **数据安全与恢复**：图片仅使用本地素材，导出前校验素材路径与尺寸；索引会自动备份，损坏时可从备份恢复或从文档文件重建。

## 安装

从 [GitHub Releases](https://github.com/TiaoFeng/Guidance/releases) 下载对应平台的发布包：

- **Windows**：下载便携版 ZIP，解压后运行 `Guidance.exe`。
- **Linux**：下载 AppImage 并赋予执行权限后运行（`chmod +x Guidance-*.AppImage`），或解压 `tar.gz` 后运行其中的 `AppRun`。

当前发布包未签名，Windows 可能显示 SmartScreen 提示，AppImage 也未附带 GPG 签名。发布包内的 `licenses/` 目录包含 `LICENSE`、`NOTICE`、`THIRD-PARTY-NOTICES.md`、本地第三方许可文件与 Qt 6.10.3 SBOM；AppImage 中的许可文件位于 `usr/share/doc/guidance/licenses/`（可用 `--appimage-extract` 查看）。也可以从源码构建，步骤见[构建与运行](#构建与运行)与 `docs/development.md`。

## 常用快捷键

- 加粗/斜体/下划线：`Ctrl+B` / `Ctrl+I` / `Ctrl+U`
- 删除线：`Ctrl+Shift+X`
- 左对齐/居中/右对齐/两端对齐：`Ctrl+L` / `Ctrl+E` / `Ctrl+R` / `Ctrl+J`
- 单倍/1.5 倍/两倍行距：`Ctrl+1` / `Ctrl+5` / `Ctrl+2`
- 增加/减少缩进：`Ctrl+M` / `Ctrl+Shift+M`
- 标题 1–3：`Ctrl+Alt+1/2/3`；正文：`Ctrl+Shift+N`
- 字体选项：`Ctrl+D`；增大/减小字号：`Ctrl+]` / `Ctrl+[`
- 复制格式/粘贴格式：`Ctrl+Shift+C` / `Ctrl+Shift+V`；清除选中格式：`Ctrl+Space`
- 上标/下标：`Ctrl+Shift+=` / `Ctrl+=`
- 链接：`Ctrl+K`；查找/替换：`Ctrl+F` / `Ctrl+H`
- 代码块：`Ctrl+Alt+C`；退出代码块：`Ctrl+Enter`
- 保存：`Ctrl+S`；新建活页本：`Ctrl+N`；新建文档：`Ctrl+Alt+N`
- 缩放：`Ctrl+滚轮` 或 `Ctrl++` / `Ctrl+-`；恢复缩放：`Ctrl+0`
- Markdown 源码：`Ctrl+Alt+M`

## 功能介绍

- 最左侧活页本列表按拼音自动排序，只显示一级活页本（不展开文档）；A–Z 快速索引。选中活页本后，右侧第二栏按手动顺序显示直接挂在该活页本下的文档；结构固定为两级，文档下不能再挂文档。旧索引中已有的嵌套文档会在加载时按原顺序扁平化到所属活页本，不丢失内容或外部链接。
- 支持「挂载本地 Markdown…」/「挂载文件夹中的 Markdown…」：把本地各处的 Markdown 文件直接挂到活页本下原地读写，不复制进数据目录。默认标题为「文件夹名-文件名」，可重命名显示标题而不改外部文件名；同一活页本内重复挂载自动去重。右键可「重新加载」「重新定位…」「解除挂载」；多选文档后可「移动到…」其他活页本或批量删除。删除活页本会删除其下文档并解除外部挂载，解除挂载/删除文档只移除 Guidance 的链接元数据，绝不会删除外部文件。缺失、变成符号链接或无法读取的外部文件会在列表中显示离线标记（灰化图标/文字与离线提示），索引仍可正常加载；离线标记在选中、点击与窗口激活时刷新，恢复文件后选择、点击当前离线项或「重新加载」即可恢复。
- 外部挂载文档默认以源码模式编辑（`Ctrl+S` 或「文件 → 保存」保存），可切换到只读排版预览；源码是唯一权威内容，预览不会回写，预览期间格式工具栏、格式菜单快捷键与替换操作均被禁用，保留查找、复制、缩放、Markdown 预览字体设置与 PDF/打印输出（源码模式同样可导出 PDF、打印和打印预览）。「视图 → Markdown 预览字体…」可单独设置预览字体队列与英文字体覆盖，默认跟随正文默认字体，代码块保持等宽；该字体同样用于外部 Markdown 的 PDF 导出。相对路径图片先做百分号解码（`%XX`，字面 `%` 写入为 `%25`），再限制在文档所在目录的规范子树内（拒绝绝对路径、URL、符号链接逃逸并沿用素材大小/解码上限），预览按规范路径去重解码并限制每文档 256 个图片引用与 64 MiB 总解码预算（超出声明尺寸预算的图片在解码前丢弃）；缩放同时作用于正文、表格内公式与外部图片，缩放或屏幕 DPR 变化时按实际物理像素重新栅格化公式；`$...$` / `$$...$$` / `\(...\)` / `\[...\]` 公式由内置的离线 MathJax 3.2.2 TeX→SVG 组件在后台工作线程按视口增量异步渲染：先立即显示源码，再只渲染视口附近公式并流式回填已有预览文档（不整篇重建），含公式表格按整表原子回填后拟合列宽；CJK `\text{}` 使用当前预览字体；预览视口内显示非模态进度浮层并可取消，视口缩放/调整尺寸或滚动后继续按需渲染，切换文档/离开预览会取消；单公式 2 秒超时，批次截止，公式数量、扫描量、图片尺寸和缓存均有上限，超时或超限时保留源码显示；扫描跳过代码、HTML 标签/注释、链接目的地、链接引用定义与图片替代文本，并保留公式所在链接/加粗等格式。PDF/打印从当前源码重新构建干净输出文档，沿用预览的图片/公式校验与嵌入流程、预览/代码字体及与预览一致的段落、标题、代码块和列表排版（按打印浅色配色渲染公式与代码块），不经过内部文档的 `assets/` 校验路径；公式失败/超限或被省略的图片会在输出前提示确认。PDF 导出可设置页面大小（A3/A4/A5/自定义及方向；小尺寸自定义页面会自动缩小边距以保证仍有可用内容宽度），并可独立覆盖正文/英文/等宽字体、正文字号（px）与正文行高；这些覆盖只作用于本次导出副本。源码与只读预览支持定位联动：从源码切到预览会定位到当前段落/公式附近；在预览中单击仍用于选择文本/定位，双击文本会回到源码对应段落，双击公式会选中完整公式范围（拖动仍可选择/复制，`Ctrl+点击` 仍打开链接）。
- 外部挂载文档通过 `Ctrl+S` / 「文件 → 保存」手动保存，关闭窗口时会保存未保存的外部文档；不会随内部文档的 350ms 自动保存写回外部文件。保存或离开前检测外部修改冲突并提供覆盖/重新加载/取消；目标缺失、被替换为非普通文件或不可用时提供「放弃修改」，避免保存或关闭无路可走。写入前再次校验目标哈希并使用原子替换，尽量保留原编码（UTF-8 或带 BOM 的 UTF-16/UTF-32）、BOM、换行风格与权限（原子替换不保证 Windows ACL/属主原样保留）。索引格式为 3（新版本可读取格式 2 并升级，旧版本会拒绝）。
- 右侧正文支持所见即所得编辑与 Markdown 源码切换，支持 HTML、ODT、PDF、Markdown 和纯文本导出；外部挂载的 Markdown 文档支持导出 PDF、打印和打印预览；源码模式下查找、替换与状态栏仍可用。源码模式复用现有格式/插入工具栏：加粗、斜体、删除线、链接、样式下拉、无序/有序列表、任务列表、引用、行内代码、代码块、表格、图片、分隔线与编辑表格入口均通过 `markdown_edit` 纯变换作用于源码并一步撤销（「编辑公式…」仅在外部挂载 Markdown 的源码模式开放，内部富文本不渲染公式）；富文本专用控件（字体、字号、颜色、对齐、缩进、行距、下划线、格式刷等）保持禁用；「插入图片」在内部文档写入 `assets/`，在外部文档只允许引用所在目录内已有图片。
- 字体设置支持字体队列 fallback、中英文不同字体覆盖（英文字体覆盖）、字号和默认字体设置；Markdown 预览可单独配置预览字体（默认跟随正文）；「视图 → 源码模式字体…」可分别配置源码标准字体（默认跟随正文，用于正文/标题/列表/引用/表格和 Markdown 语法）与代码等宽字体（默认跟随系统等宽，用于源码和外部 Markdown 预览/PDF 中的围栏/缩进代码块及行内代码）；列表编号/项目符号的字体与缩进会随当前格式自动对齐。
- 支持标题书签与导航窗格、高亮、文字颜色、上下标、列表、引用、任务列表、行内代码与代码块；高亮与文字颜色按钮带预设调色板，可再次点击切换或从菜单清除；代码中的中文与全角字符按两个等宽字符格对齐（运行时计算，不写入保存文件）。
- 文档缩放会同时缩放正文、显式字号、标题、列表与图片，仅影响显示，不改变保存尺寸。
- 图片支持拖动移动、拖拽缩放（右侧、底部、右下角手柄）、旋转、恢复长宽比、恢复默认尺寸、自动缩小超大图片；按 Enter 或使用右键菜单可在图片后插入新段落，图片段落行距会自动收紧并在删除图片后恢复；图片右键可打开图片或所在目录。
- 表格支持鼠标拖动列边界调整列宽，以及增删行列、合并单元格等操作；窗口变窄时表格仅在显示时压缩，保存与导出的仍是原列宽，变宽后自动恢复且不触发保存。打印/PDF 导出时超出页面宽度的表格与图片会按页面宽度适配，不改变文档保存尺寸。
- 剪贴板支持保留格式或纯文本复制粘贴；粘贴 Chromium HTML 时保留格式；默认保留格式与撤销历史步数可设置。
- 图片仅支持本地文件插入/拖放与已有素材；粘贴 HTML 时只把内嵌的 `data:` 图片保存到素材目录（单次最多转换 20 张，超出部分会被丢弃；若在「视图」中关闭该选项，内嵌图片同样会被丢弃），远程（http/https）、协议相对与 `file://` 图片不会联网下载或读取本地文件，会被丢弃，粘贴时丢弃的图片数量会在状态栏提示；素材使用引用管理，会话结束时清理未引用素材，Ctrl+Z 可恢复。导出时会把无法解析的图片（不在素材目录中、经符号链接指向外部、过大或无法解码）剔除并提示；Markdown 源码中含空格或括号的素材名以尖括号目的地保存（如 `](<assets/a b.png>)`），重新打开自动还原。
- 数据默认保存在 `~/.Guidance`，可在「文件」→「数据保存位置」切换为当前目录的 `./.Guidance` 或自定义目录；首次保存索引时及之后至少间隔 10 分钟会自动备份为 `diary.before-<时间戳>.json`（保留最近 5 份），索引损坏时可从备份恢复或从文档文件重建。注意备份内容仅限索引文件，不包含历史文档内容与素材；恢复备份时若其引用的文档文件已不存在，恢复会失败，请改用重建。恢复后自动保存只会清理本次会话加载过的文档文件，备份之后新建的文档文件不会被删除。
- 工具栏可拖动停靠和浮动，布局与界面样式自动保存；「视图」菜单可恢复默认布局、调整左右留白和光标样式。

## 构建与运行

需要 Qt 6.10.3（Widgets、Svg、PrintSupport、GuiPrivate、Qml）和 CMake ≥ 3.22。

日常开发用 CMake 预设：复制 `CMakeUserPresets.json.example` 为 `CMakeUserPresets.json`（已在 `.gitignore` 中，仅本机使用），填入 Qt 前缀后：

```powershell
cmake --preset local-dev
cmake --build --preset local-dev
ctest --preset local-dev
```

安装了 `just` 时也可用 `just build`、`just test`、`just clean`，Windows 与 Linux/WSL 上另有 `just run`（见 `justfile`）；Linux/WSL 的 `just test` 按 CI 设置 `QT_QPA_PLATFORM=offscreen` 与 `GUIDANCE_REQUIRE_SYMLINK_TESTS=1`。仓库自带的 `dev` / `debug` / `package` 预设从环境变量 `QT_ROOT` 读取路径（Linux/WSL 始终使用这些预设），`local-*` 预设仅在 Windows 继承它们并注入本机路径。预设不指定生成器，沿用平台默认（Windows 为 Visual Studio 多配置，Linux 为 Unix Makefiles）；可用 `CMAKE_GENERATOR` 环境变量改选 Ninja。`package` 预设开启 `GUIDANCE_DEPLOY_RUNTIME`，把 Qt 运行时部署到可执行文件旁；开发构建不部署，`just run` 会从 CMake 缓存补齐 Qt 的运行时 `PATH`。`guidance_core` 只预编译 `<QtCore>/<QtGui>`，`guidance_ui` 与测试按需补充 Qt 模块头。

不使用预设时也可直接指定参数：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DGUIDANCE_BUILD_TESTS=ON \
      -DCMAKE_PREFIX_PATH="<Qt prefix>"
cmake --build build
ctest --test-dir build --output-on-failure
./build/Guidance
```

开发构建已在 Qt 6.10.3（MSVC 2022）上验证；`src/core/undohistory.cpp` 使用 Qt 私有头文件，升级 Qt 后需重新验证。`-DGUIDANCE_BUILD_TESTS=ON` 构建回归测试 `guidance_tests`（290 个测试槽，按领域拆分；测试进程检查 `:/icons`、`:/media` 资源链接成功；完整基线见 `docs/development.md`）。符号链接测试默认在无权限环境中按环境跳过；设置 `GUIDANCE_REQUIRE_SYMLINK_TESTS=1` 后建链失败直接失败（Windows 可先尝试开发者模式下的非提权建链，CI 的 Windows/Linux 测试步骤均开启严格模式），部分 Unix 权限用例在 Windows 上跳过。

GitHub Actions 按同一组命令运行 Windows 与 Linux 的 Release 构建和测试（`.github/workflows/ci.yml` → `.github/workflows/build.yml`）。向 `origin` 推送 `v*` 标签会触发 `.github/workflows/release.yml`，打包并发布 Windows 便携 ZIP、Linux AppImage 与 tar.gz 到 GitHub Releases；也可在 Actions 页面手动运行 `Release` 且不勾选 `publish`，只下载打包产物做验证。Windows/Linux 的打包逻辑分别在 `packaging/package-windows.ps1` 与 `packaging/package-linux.sh` 中（workflow 只传参调用），Windows 便携 ZIP 在干净暂存目录里重新部署 Qt 并附带 MSVC CRT，不含测试程序与 PDB。

## 项目结构

```text
.
├── src/
│   ├── app/
│   │   ├── main.cpp              # 启动入口
│   │   └── diary_window.{h,cpp}  # Diary 主窗口与交互调度
│   ├── core/
│   │   ├── document.{h,cpp}      # RichDocument 元数据与 HTML 往返
│   │   ├── markdown.{h,cpp}      # Markdown 读写、表格约束、图片名与缩放状态清理
│   │   ├── image_utils.{h,cpp}   # 图片解码上限、导出校验、分页适配与安全图片解析
│   │   ├── linked_document.{h,cpp} # 外部 Markdown 路径校验、编码/行尾读写与冲突检测
│   │   ├── entry_files.h         # 词条命名、分配与恢复辅助
│   │   ├── markdown_edit.{h,cpp} # 源码模式 Markdown 编辑纯变换
│   │   ├── markdown_math.{h,cpp} # 源码/预览共享公式扫描与源码范围
│   │   ├── markdown_table.{h,cpp} # 顶层 GFM 表格解析、写回与元数据更新
│   │   ├── monometrics.{h,cpp}   # CJK 纯度量（使用 Qt 与本地 East Asian Width 表）
│   │   ├── eaw_wide_ranges.inc   # Unicode 宽字符范围表（W/F）
│   │   ├── path_utils.{h,cpp}    # 路径与 URL 策略
│   │   ├── preference_keys.h     # 集中定义的偏好键与默认值
│   │   ├── preferences.{h,cpp}   # 偏好设置与数据目录
│   │   ├── size_limits.h         # 共享大小上限
│   │   ├── stale_lock.h          # 锁文件过期判定
│   │   └── undohistory.{h,cpp}   # 撤销栈裁剪与无撤销派生编辑
│   ├── storage/
│   │   ├── entry_record.h         # UI 无关的 EntryRecord 词条记录树
│   │   ├── assetrefs.{h,cpp}     # 素材引用收集与清理
│   │   ├── diary_store.{h,cpp}   # 基于 EntryRecord 的索引/词条读写、备份与恢复
│   │   └── json_io.{h,cpp}       # JSON 原子写入
│   └── ui/
│       ├── writing_page.{h,cpp}  # 编辑画布：拖拽、图片/表格、列表与派生状态
│       ├── editor.{h,cpp}        # 模式切换、缩放与操作接线
│       ├── office.{h,cpp}        # 菜单/工具栏、搜索、导出与打印适配
│       ├── formatting.{h,cpp}    # 格式、颜色、图片与表格对话框
│       ├── external_preview.{h,cpp} # 外部文档只读预览（相对图片、公式占位与结果回填）
│       ├── formula_editor_dialog.{h,cpp} # 公式编辑与实时渲染
│       ├── formula_renderer.{h,cpp} # MathJax TeX→SVG 异步渲染（QJSEngine 工作线程、超时与缓存）
│       ├── pdf_export_dialog.{h,cpp} # PDF 页面/字体/字号/行高导出选项
│       ├── table_editor_dialog.{h,cpp} # 表格网格编辑与实时预览
│       ├── tree.{h,cpp}          # 活页本树（全拼排序键、数字自然排序）、记录适配、离线标记与选择恢复
│       ├── pinyin_readings.inc   # 汉字全拼读音表
│       └── guidance_highlighter.{h,cpp}  # 应用侧源码高亮
├── tests/                        # Qt Test 回归测试（按领域拆分为 10 个套件）
├── third_party/qmarkdowntextedit/  # vendored 编辑器与高亮器（补丁见 PATCHES.md）
├── third_party/mathjax/          # 公式预览用 MathJax 3.2.2 TeX→SVG bundle（Apache-2.0，补丁见 PATCHES.md）
├── third_party/qt-6.10.3/        # Qt 6.10.3 官方 SBOM（qtbase / qtsvg / qtdeclarative）
├── packaging/                    # Windows ZIP / Linux AppImage、tar.gz 打包脚本、许可清单与桌面集成文件
├── resources/                    # 工具栏图标与许可文件、Windows 版本资源模板（应用图标由 packaging/guidance.png 提供 Linux 集成）
├── docs/                         # 开发说明与上游分叉说明
├── .github/workflows/            # CI、发布与 lint 工作流
├── resources.qrc                 # Qt 资源清单
├── CMakeLists.txt
├── CMakePresets.json             # 开发/调试/打包预设（路径读 QT_ROOT）
├── CMakeUserPresets.json.example # 本机预设模板（复制为已忽略的 CMakeUserPresets.json）
├── justfile                      # 可选的 just 封装（build/test/clean/run）
├── LICENSE
├── NOTICE
├── THIRD-PARTY-NOTICES.md
└── README.md
```

## 许可证

本项目基于 [serial2007/Guidance](https://github.com/serial2007/Guidance) 的 `4da01768bf`（Initial commit）演进而来；上游自提交 `120ef3c` 起采用 [MIT License](https://github.com/serial2007/Guidance/blob/120ef3c62429fbc9a9e27c3df8f95dfbe22ce03b/LICENSE)。本项目原创部分采用 [BSD 3-Clause License](LICENSE)，基于上游代码的衍生部分保留上游 MIT 版权与许可声明，详见 [`NOTICE`](NOTICE) 与 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。

## 声明与鸣谢

- 项目完全由 AI 构建；
- 本项目基于 [serial2007/Guidance](https://github.com/serial2007/Guidance)（MIT License，Copyright (c) 2026 Guidance contributors）；
- 使用 [Qt 6](https://www.qt.io/) 开源版（LGPL-3.0）；
- 源码高亮与编辑器组件来自 [qmarkdowntextedit](https://github.com/pbek/qmarkdowntextedit)（MIT）；
- 公式预览使用内置的 [MathJax](https://www.mathjax.org/) 3.2.2 TeX→SVG 组件（Apache-2.0，本地补丁见 `third_party/mathjax/PATCHES.md`）；
- 图标来自 KDE 的 [Breeze](https://invent.kde.org/frameworks/breeze-icons) 与 [Oxygen](https://github.com/KDE/oxygen-icons) 图标主题（LGPL-3.0-or-later）；
- 更多第三方组件的版权与许可证见 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。
