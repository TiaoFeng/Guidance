# 开发说明（Guidance）

## 目录结构

源码按模块分层，依赖方向单向：`app → ui → storage ↔ core`，
`core` 不反向包含 UI/storage；`core` 不链接 QtWidgets，`monometrics`
头文件只保留声明与度量常量（Unicode 表与实现细节藏在 `monometrics.cpp`）。

```
src/
  app/
    main.cpp                  # 参数解析、资源初始化、启动
    app_language.{h,cpp}      # 内置 QTranslator：统一 Qt 标准按钮中文文案
    diary_window.{h,cpp}      # Diary 主窗口（对话框与 UI 调度）
  core/
    preference_keys.h         # 集中定义的偏好键与默认值
    preferences.{h,cpp}       # preferences()/dataDirectory()/数据目录策略与偏好存储
    path_utils.{h,cpp}        # 路径规范化、目录包含检查（含 canonical 辅助）、外部 URL 策略
    monometrics.{h,cpp}       # 纯 CJK 度量（声明与实现分离，使用 Qt 与本地 Unicode 表）
    eaw_wide_ranges.inc       # Unicode East Asian Width W/F 范围表
    undohistory.{h,cpp}       # 撤销栈裁剪、applyWithoutUndo
                              #   （Qt 私有头隔离在 undohistory.cpp）
    markdown.{h,cpp}          # Markdown 读写、表格约束、图片名编解码、
                              #   列表缩进与缩放元数据清理
    markdown_edit.{h,cpp}     # 源码模式纯文本 Markdown 编辑变换
    markdown_math.{h,cpp}     # 源码/预览共享公式扫描与源码范围
    markdown_table.{h,cpp}    # 顶层 GFM 表格解析、写回与宽度元数据更新
    document.{h,cpp}          # RichDocument 元数据与 HTML 往返（清理派生状态）
    image_utils.{h,cpp}       # 图片解码上限、GuidanceDocument、导出校验
                              #   与嵌入、剪贴板 data: 图片、MIME、分页适配、
                              #   外部文档目录子树内的图片解析
    linked_document.{h,cpp}   # 外部 Markdown 路径校验、编码/BOM/行尾读写、
                              #   SHA-256 冲突检测与 QSaveFile 原子写
    entry_files.h             # 词条命名、分配、EntryPayload 校验/规范字节、
                              #   备份文件名解析与恢复辅助
    size_limits.h             # 共享大小上限（JSON/粘贴/Rich 元数据/备份）
    stale_lock.h              # 锁文件过期判定（纯函数）
  storage/
    entry_record.h            # UI 无关的 EntryRecord 词条记录树
    diary_store.{h,cpp}       # DiaryStore：基于 EntryRecord 的索引/词条读写、备份与恢复
    assetrefs.{h,cpp}         # 素材引用收集与清理
    json_io.{h,cpp}           # JSON 原子写入（QSaveFile + 权限）与有界读取
  ui/
    writing_page.{h,cpp}      # WritingPage（拖拽、表格/图片移动与缩放、CJK 派生状态、
                              #   列表缩进、图片段落归一化）
    editor.{h,cpp}            # Editor（模式切换、缩放、序列化去抖、操作接线）
    office.{h,cpp}            # 菜单/工具栏/搜索/导出/格式同步、分页输出适配
    formatting.{h,cpp}        # Formatting 对话框、格式/颜色操作
    external_preview.{h,cpp}  # 外部文档只读预览：相对图片解析、公式占位替换
    formula_editor_dialog.{h,cpp} # 公式源码编辑与实时离线预览
    formula_renderer.{h,cpp}  # MathJax TeX→SVG（QJSEngine 工作线程与缓存）
    pdf_export_dialog.{h,cpp} # PDF 页面/字体/字号/行高选项及持久化
    table_editor_dialog.{h,cpp} # 表格网格编辑、对齐与实时预览
    tree.{h,cpp}              # Entry/Tree/Branch/Alphabet、全拼排序键
                              #   （单字默认读音，多音字不区分语境；
                              #   数字段按数值自然排序）、
                              #   EntryRecord ↔ 树节点适配、恢复选择
    pinyin_readings.inc       # 汉字全拼读音表（U+3400..U+9FFF）
    guidance_highlighter.{h,cpp}
                              # 应用侧源码高亮子类（承接 vendored 钩子）
tests/
  test_main.cpp               # 临时 QSettings、资源校验、依次运行各套件
  test_support.h              # 共享 fixture（临时目录、RestoreDir 等）
  test_core.cpp               # URL/路径/图片解码/JSON 权限等核心边界
  test_markdown_document.cpp  # Markdown、富文本与缩放元数据往返
  test_mono_undo.cpp          # CJK 等宽度量与撤销栈
  test_tree_order.cpp         # 全拼排序键、数字自然排序、排序与字母跳转
  test_assets_export.cpp      # 素材清理、导出校验与分页适配
  test_editor.cpp             # 编辑器粘贴/颜色/图片拖拽缩放/缩放/列表/代码块/
                              #   图片段落/序列化去抖
  test_search_tables.cpp      # 查找替换与表格宽度
  test_storage_recovery.cpp   # DiaryStore、备份与损坏恢复
  test_naming.cpp             # 词条命名与分配
  test_external_docs.cpp      # 外部 Markdown 链接/路径/编码保存、预览图片与
                              #   公式、活页本移动与删除语义
third_party/mathjax/
  LICENSE                     # MathJax Apache-2.0 许可文本
  PATCHES.md                  # vendored 本地补丁清单
  mathjax_bundle.js           # 上游适配 QJSEngine 的 TeX→SVG bundle
third_party/qmarkdowntextedit/
  PATCHES.md                  # vendored 本地补丁清单与升级重放步骤
third_party/qt-6.10.3/
  *.cdx.json                  # Qt 官方 qtbase/qtsvg/qtdeclarative SBOM（随发布包分发）
packaging/
  package-windows.ps1         # Windows 便携 ZIP 打包（CI 与本地 dry-run 共用）
  package-linux.sh            # Linux AppImage/tar.gz 打包（CI 调用）
  license-files.txt           # 随发布包复制的许可文件清单（保持相对路径）
  Guidance.desktop            # Linux 桌面入口（AppImage 集成）
  guidance.png                # 应用图标（AppImage 集成）
```

构建按层拆成静态库，依赖由 CMake 目标边界强制执行：
`guidance_core`（仅 `src/core`，PUBLIC `Qt6::Gui`，PRIVATE
`Qt6::GuiPrivate`）、`guidance_storage`（`src/storage`，只依赖
`guidance_core`，不依赖 QtWidgets）、`guidance_ui`
（`src/ui` 与 vendored qmarkdowntextedit，PUBLIC `guidance_storage`/
`Qt6::Widgets`/`Qt6::PrintSupport`，PRIVATE `Qt6::Svg`/`Qt6::Qml`）与
`guidance_app`（`diary_window`，主程序与测试共用）；`Guidance` 只含
`main.cpp` 与资源。各目标只暴露本层 include 目录（vendored 目录随 UI
公开），不再有全局根目录 include。Qt 资源经 `guidance_res` OBJECT 库
链接，避免静态库吞掉 `.qrc` 初始化。`windeployqt` 只挂在 `Guidance`
可执行目标上，由 `GUIDANCE_DEPLOY_RUNTIME` 控制（默认关闭，`package`
预设开启）。`app_language.cpp` 在 `QApplication` 创建后立即安装一个只处理
`QPlatformTheme` 标准按钮源字符串的内置 `QTranslator`，使 `QMessageBox`、
`QDialogButtonBox`、`QInputDialog`、`QColorDialog` 和非原生 `QFileDialog`
的 OK/Cancel/Yes/No 等按钮与自定义中文按钮一致；不依赖外部 `.qm` 文件，
也不改变操作系统原生对话框跟随系统语言的行为。

## 派生视图状态与存储边界

派生视图状态只影响当前显示或输出克隆，不进入撤销栈、不标脏、不触发
`edited()`；加载、缩放、字体切换、窗口宽度变化和编辑后按需重算，
保存/导出/复制前剥离：

| 状态 | 运行时载体 | 生成与清理 |
| --- | --- | --- |
| CJK 等宽间距 | `FontLetterSpacing` + `MonoMeta::CjkSpacing` | `WritingPage::applyMonoSpacingBlocks()` 计算；输出前由 `Markdown::stripMonoSpacing()` 清理，富文本/导出克隆也在各自清理步骤中移除 |
| 列表缩进 | `QTextDocument::indentWidth` | `Markdown::listIndentWidth()` + `WritingPage::applyListLayout()`；不序列化，导出克隆重算 |
| 列表标记字体 | 块字符格式字体 + `FontMeta::AutoFamily`；用户显式字体记在 `FontMeta::Queue` / `English` | `Editor::applyListMarkerFonts()` 生成派生字体；`stripDerivedFontFamilies()` 清除自动派生字体，显式字体正常保存 |
| 图片段落行高 | 100% 比例行高 + `BlockMeta::ImageLineHeight` | `Markdown::normalizedImageParagraphFormat()` + `WritingPage::normalizeImageParagraphs()` / 派生通道；标记不序列化，图片移除后恢复正文/标题行高 |
| 表格显示适配 | `TableMeta::OriginalConstraints` 保存原始列宽，当前列约束用于显示 | `WritingPage::fitTablesToWidth()`；`Markdown::restoreTableWidths()` 在序列化/导出前恢复 |
| 图片显示适配与缩放 | `ImageMeta::WantedWidth/Height`、`ZoomMeta::*`、文档属性 `guidanceZoomFactor` 与首块镜像 `ZoomMeta::DocumentFactor` | `Editor::applyDocumentZoom()` 与 `WritingPage::fitLargeImages()` 生成；`restoreImageSizes()` + `stripZoomState()` 在保存/导出/复制前清理，逻辑尺寸以 `ZoomMeta` 基值为准 |

`WritingPage::applyMonoSpacingBlocks()` 在同一派生通道中调用
`applyListLayout()`；`Editor` 通过 `WritingPage::enforceListMarkerFonts`
钩子接入 `applyListMarkerFonts()`，`refreshListFormatting()` 同时刷新
标记字体与缩进。缩放/字体切换代码在更新默认字体后应调用
`applyMonoSpacing()`，至少也要调用 `applyListLayout()`；导出/打印克隆
在 `prepareOutputDocument()` 中重算缩进并剥离缩放状态。

### 源码模式字体与布局

- 源码模式使用 `QMarkdownTextEdit`（`GuidanceSourceEdit`）。上游的临时
  悬挂缩进会在 `paintEvent`/鼠标键盘事件中直接改写可见列表块的
  `QTextLayout`，但不更新 `QPlainTextDocumentLayout` 的块几何，换行列表项
  会与后续块重叠，点击/滚动后又因布局重算而跳动；Guidance 在
  `GuidanceSourceEdit` 构造时调用 `setHangingIndentEnabled(false)` 关闭该
  行为（应用侧设置，无需 vendored 补丁）。
- 源码字体偏好为 `sourceFontOverride`/`sourceFontQueue`（标准字体，默认
  跟随正文默认字体）和 `sourceCodeFontOverride`/`sourceCodeFontQueue`
  （代码等宽字体，默认跟随系统等宽字体）。`Editor::refreshSourceHighlightFormats()`
  统一设置源码 widget/document 默认字体、行号区字体、按代码字体计算的
  tab stop、块光标宽度，并通过 `GuidanceMarkdownHighlighter::refreshTextFormats()`
  把代码字体队列写入所有代码状态（围栏/缩进代码块、行内代码及代码 token）。
  表格不再使用代码格式，显式清除 vendored `Table` 的固定字体后继承标准
  源码字体；`MonoMetrics::codeFontFor()` 按代码格式中的字体队列计算 CJK
  等宽间距。源码标准字体只影响源码视图，不改变富文本或 Markdown 预览；
  代码等宽字体同时用于源码以及外部 Markdown 预览和 PDF/打印输出中的围栏/
  缩进代码块与行内代码（`applyExternalPreviewCodeFont()`）；内部富文本
  PDF/打印仍使用富文本自身格式；预览标准字体仍由 `markdownPreview*` 偏好独立控制。
- 可编辑源码模式不再显示独立的 Markdown 工具栏，而是复用现有格式/插入工具栏：样式下拉、加粗/斜体/删除线、链接、无序/有序列表、引用、任务列表、行内代码、代码块、分隔线、表格、图片以及「编辑表格…」均绑定现有动作或放入现有插入工具栏，仅在可编辑源码模式启用；「编辑公式…」只在外部挂载 Markdown 的可编辑源码模式显示和启用（内部富文本不渲染 `$…$`，源码双击公式同样不开放给内部文档）。源码命令通过 `markdown_edit` 纯变换生成标记，一步撤销且只修改 `source`，不触碰隐藏的富文本页。富文本专用的字体/字号/颜色/对齐/缩进/行距/下划线与格式刷在源码模式禁用；只读预览禁用全部编辑动作与整条工具栏。公式/表格光标上下文可打开 `formula_editor_dialog`/`table_editor_dialog`，两者使用共享语法扫描与实时预览并替换原范围；表格编辑器预览支持双击公式打开编辑框写回单元格，并在网格输入时以临时覆盖实时刷新预览（公式异步渲染并按代次取消过期批次）。数据行单元格数多于表头的表格会拒绝网格编辑并提示先在源码整理，不会静默截断多余文本；源码插入块始终置于末尾 `guidance-tables` 元数据注释之前，公式弹窗回写基于当前网格文本，避免覆盖弹窗期间的较新输入。源码插入图片在内部文档写入 `assets/`，在外部文档只能引用文档目录规范子树内已有图片。`Office::applyMenuBarStyle()` 为菜单栏维护分组的禁用调色板，并在样式表中为 `QMenuBar::item:disabled` 显式设置与菜单栏背景混合的禁用文字色（避免无伪状态 `color` 覆盖禁用态），使 Markdown 源码/只读预览下不可打开的顶级菜单标题明显变灰；编辑动作的启用白名单与只读守卫不变。
- 外部 Markdown 的源码↔只读预览联动：预览渲染时记录公式 `SourceStart/SourceEnd` 运行时范围，并用保守文本锚点建立块级源码映射；切到预览按源码光标/公式定位滚动；预览中单击和拖动保留选择/定位，双击文本回源码对应段落或双击公式选中完整公式（`Ctrl+点击` 仍跟随链接）。映射只存在于内存，异步公式回填后重建。
- PDF 导出使用独立选项（页面大小 A3/A4/A5/自定义、方向；挂载 Markdown 还支持正文/英文/等宽字体、px 字号与正文行高覆盖），只作用于导出副本，不修改预览/源码字体偏好。Qt 6.10 PDF 引擎按 `FaceId` 缓存可变字体子集且 `QTextCharFormat` 不带可变轴，因此 `stabilizeVariableFontWeights()` 在 PDF/打印输出副本上把可变字体统一为 Normal 字重、用矢量描边模拟粗体，避免整篇被首个 run 的字重覆盖；静态字体保持真实字重。该折中会让可变字体的粗体以矢量路径输出（不可选中/搜索），Light/Medium 等字重归一到 Normal；需要可选文本时可改用静态导出字体。

## 外部 Markdown 挂载与预览边界

- 索引格式为 3；新加载器仍可读取格式 2 并在下一次保存时升级，旧版本会
  拒绝格式 3。外部挂载条目的链接路径、显示标题保存在对应的
  `entries/*.json` 的可选 `link` 字段中（`diary.json` 节点形状不变），
  外部正文绝不写入内部文档文件；`DiaryStore::save()` 不读写外部文件。
- 外部路径在挂载时规范化且必须是 `.md`/`.markdown` 常规文件，拒绝
  Guidance 数据目录内部目标。每次读写前重新验证规范路径未被替换为
  符号链接或移走；缺失、变成符号链接或无法读取（含编码不支持）时，
  条目在列表中显示离线标记（灰化图标/文字与离线提示），链接保持不变、
  索引仍可正常加载并可重新定位；恢复文件后选择、点击当前离线项或
  「重新加载」即恢复在线。离线标记在选中、点击与窗口激活时重新判定，
  但不可读/编码不支持/超过 16 MiB 只在真正打开时才被发现。
- 外部写入只由 `Ctrl+S` /「文件 → 保存」/ 关闭窗口保存/离开提示触发：
  `linked_document.*` 记录编码、BOM、行尾并做 SHA-256 冲突检测，
  `writeLinkedDocument()` 在替换前再次校验目标字节哈希（策略为
  `RequireUnchanged` / `AllowCreate` / `Overwrite`），`QSaveFile` 原子写并
  尽量保留权限（原子替换不保证 Windows ACL/属主原样保留）；内部文档的
  350ms 自动保存不会写回外部文件。关闭窗口会保存未保存的外部文档，遇外部
  修改冲突时提示覆盖/重新加载/取消；目标缺失、被替换为非普通文件或不可用
  时提供「放弃修改」以免保存/关闭无路可走，放弃会同步把编辑器文本复位到
  最近一次读取的内容。离开干净的外部文档后会释放其内存状态，再次选中时
  重新读取。
- 外部文档的源码文本是唯一权威内容；富文本页面为只读预览
  （`Editor::renderExternalPreview()`），不可回写或序列化。可编辑源码模式
  （内部或外部）复用格式/插入工具栏，按模式把源码可复用动作分派到
  `source`，并通过 `Office::updateModeControls()` 启用样式下拉、关闭
  字体/字号下拉与格式刷；字体、字号、颜色、对齐、缩进、行距、下划线等
  富文本专用动作与只读预览模式下的全部编辑动作保持禁用。只读预览期间
  `Editor::syncModeAvailability()` 关闭整条格式/插入工具栏、所有菜单动作
  快捷键与替换动作/按钮，只保留查找、复制、缩放、Markdown 预览字体设置与
  PDF/打印输出；`heading()`、`list()`、`task()`、`blockStyle()`、
  `setInlineCode()`、`insertLink()`、`applyCharStyle()` 等富文本入口带
  模式/只读守卫，源码动作以 `isSourceMode()`/`raw` 显式守卫（源码控件本身
  不设为只读），避免在预览中修改隐藏源码或源码模式下污染隐藏富文本页。
  `Formatting::changeSelection()`/`picture()`/`table()`/`fonts()`、
  `Office::changeFont()`/`paragraph()` 以及段落对齐/缩进/行距动作均有
  只读守卫，格式刷在只读页面禁用并复位。外部源码模式下「文件 → 保存」
  与标准工具栏保存动作可用，外部源码/预览模式还保留「导出为 → PDF…」、
  打印、打印预览与页面设置，其余导出格式和文件动作仍禁用；
  `Office::runReplace()` / `runReplaceAll()` 另有只读守卫。预览中的相对图片先对 Markdown 目的地做百分号解码
  （任意 `%XX` 均解码；字面 `%` 写入时编码为 `%25`，因此手写历史文件中的
  字面 `%XX` 会被解码为对应字节），再通过
  `resolveExternalDocumentImage()` 限制在文档所在目录的规范子树内，并
  沿用 `kMaxImageBytes`/像素/解码上限；拒绝绝对路径、URL、`..`、反斜杠、
  冒号和符号链接逃逸。预览图片按规范路径去重解码（同一文件的不同写法
  共享一个 QImage），每文档最多 `kMaxPreviewImages`（256）个图片引用且
  总解码预算 64 MiB；解码前先用 `QImageReader::size()` 按声明尺寸估算
  预算，超出预算的图片不再分配像素，解码后的实际字节数仍做二次校验。
  预览期间文档 `baseUrl()` 指向外部文档目录、资源同时按相对名与解析后的
  URL 缓存（离开预览恢复数据目录），并沿用内部排版的段落/标题/代码块
  归一化与字体队列；预览字体由独立偏好（`kMarkdownPreviewFontOverride`、
  `kMarkdownPreviewFontQueue`、`kMarkdownPreviewEnglishFontOverride`）控制，
  未启用时跟随正文默认字体，启用后仍沿用正文字号，代码块保持等宽；
  离开外部模式时恢复正文默认字体并清空脚本字体派生缓存。外部图片记录
  `ZoomMeta::ImageWidth/Height`，所有公式图片都记录
  `PreviewMeta::FormulaBaseWidth/Height`，因此缩放会同时作用于正文公式、
  表格公式和外部图片。公式定界符支持 `$...$`、`$$...$$`、`\(...\)` 与
  `\[...\]`，并接受行内美元定界符内侧的对称/单侧空白（解析时去掉首尾空白，
  源位置仍指向实际 TeX 正文）；`\(`/`\[` 仅在成对出现时按公式处理，
  `\\[2pt]` 等 TeX 换行不会提前闭合块级公式；以数字开头的美元公式保持简单
  货币守卫（`$5 ... $10` 不配对），闭合 `$` 后紧跟数字在非货币公式中允许，
  公式内未配对反引号按普通字符继续扫描。公式解析的安全预算为
  5000 个公式 / 512 KiB 总源码，另有解析扫描预算
  （`max(512 KiB, 4 × 源码长度)`）防止异常分隔符导致平方级扫描，超出时
  状态栏提示并保留剩余源码显示；行内公式扫描缓存当前行尾避免重复查找
  行尾，闭合分隔符搜索跳过围栏代码块、行内代码、HTML 标签/注释、链接
  目的地与链接引用定义（含块引用内围栏），块引用中的围栏代码保持原文；
  公式替换保留占位符原有字符格式（链接锚点、加粗等）。
- 公式按唯一 `(TeX, display)` 在最多 2 个 QJSEngine 工作线程异步流式渲染，
  每次转换创建新的 MathJax 输入 jax 与文档实例以隔离 `\def`/`\newcommand`
  等状态；单公式默认 2 秒超时，由 watchdog 线程调用
  `QJSEngine::setInterrupted()` 中断后按渲染失败处理。预览先同步生成可读
  文本（公式暂以源码显示并带 `PreviewMeta::FormulaSpan/FormulaRequest/
  FormulaStandalone` 运行时标记）并立即显示，再只为视口上下缓冲区内的公式
  提交小批次（`kFormulaBatchRequestLimit`）并等待滚动重新排程；Deferred 占位
  字面量在插入前把公式源码内部换行归一为空格，保证一个逻辑公式只占一个
  block/fragment，原始 `span.source`（含换行）继续用于 MathJax、请求缓存键和图片
  `FormulaSource`；回填扫描时再按 `FormulaSpan`/`SourceStart`/`SourceEnd`/
  `FormulaRequest` 合并相邻的拆分 fragment，防止多行公式按行重复插入图片。
  worker 每完成
  一个请求就回调，主线程先暂存结果，待本批全部完成（或 `kFormulaApplyMaxWaitMs`
  为慢公式兜底等待到期）后合并回填，只替换带标记的公式 fragment，不重新解析
  整篇 Markdown；用户正在滚动时普通公式结果暂缓回填，滚动静止后再应用。含公式的
  表格是原子布局组：只要
  表格任一行进入视口附近就提交整张表的待渲染请求，结果先暂存，待表内公式全部
  成功或失败后一次性回填并只拟合一次列宽；Deferred 构建按所属表格（或表格外
  正文）作用域去重请求，避免共享公式跨表提前回填、误触发离屏表格或残留
  Pending；用 `PreviewMeta::FormulaTablePending` 标记待处理表格，
  `fitTablesToWidth()` 在标记清除前跳过它，避免混用源码和图片测量列宽导致列宽
  坍缩或公式被整体缩小。表格组拟合后立即刷新已渲染公式栅格，即使文档仍有
  离屏公式未完成。回填时以顶部可见行为滚动锚点（由随编辑自动调整的
  `QTextCursor` 跟踪，块内行高变化也会补偿），延迟重建源码映射；初始预览渲染
  完成后先完成一次完整文档布局，避免长文档被 Qt 懒布局按外推高度初始化滚动条。
  增量回填不通过 `QTextDocument::setLayoutEnabled(false)` 暂停布局：Qt 重新启用
  布局会触发整篇重排，长文档上会瞬时重置滚动范围并夹紧滚动位置；单个编辑块已
  足以把一批替换合并为一次局部 `documentChanged()`。表格组开始后不因滚动取消，
  普通公式批次仍会按新视口重新排程；预览视口调整尺寸或缩放变化也会触发防抖
  视口重排。视口附近没有待处理
  公式或离开预览后启动约 3 秒的可取消空闲定时器，到期才释放 worker 的
  QJSEngine 堆，期间继续滚动或切换文档可复用热 worker；编辑器销毁时立即释放。
  公式较多时在预览
  视口右下角显示不抢焦点的窗口内进度浮层（含取消按钮，不拦截滚动，宽度受
  视口限制）：浮层以 `WritingPage` 而非滚动 `viewport` 为父控件，按映射到
  `WritingPage` 坐标的 viewport 矩形锚定并响应 area/viewport 的
  Resize/Move/Show，因此滚动 Markdown 内容不会带走或闪回进度条；离开预览、
  切换或加载文档都会取消未完成任务，旧结果按代次校验丢弃。SVG 缓存只保存非空
  结果，上限 4096 项 / 32 MiB（按 UTF-16 实际字节
  计），按最近使用淘汰；单个非流式批次累计 SVG 上限 32 MiB 并有 30 秒截止，
  QImage 缓存按字号/颜色/显示模式/逻辑显示尺寸/目标像素比例做最近使用淘汰，
  上限 2048 项 / 64 MiB，单张公式栅格不超过 4M 像素和 8192 边长，单次预览
  公式栅格总量上限 128 MiB；再调用内置 MathJax 3.2.2 bundle 生成 SVG 后按
  目标物理分辨率栅格化（目标像素比例为屏幕 `devicePixelRatio`，预览缩放通过
  格式逻辑尺寸参与），使公式图片与 `QTextEdit` 实际绘制的物理像素网格对齐，
  避免固定 2x 图被无平滑缩放产生毛边；超预算时先降低目标比例而不是丢弃公式
  （1x 也放不下的超大公式仍回退源码）。公式图片格式保存仅运行时的 `PreviewMeta::FormulaSource`/
  `FormulaDisplay`，预览缩放或屏幕 DPR 变化时从渲染器缓存重取 SVG 并重新
  栅格化现有图片，不重新解析 Markdown、不改变 `FormulaBaseWidth/Height`
  逻辑尺寸基准、不触碰源码或撤销状态；CJK 等 MathJax 数学字体缺少的字符在
  SVG 中以 generic `font-family` 的 `<text>` 输出，栅格化前按预览字体队列用
  `QRawFont` 选择实际覆盖字符的单个 family 替换，并把字体队列纳入 QImage
  缓存键（SVG 缓存仍与字体无关）；`FormulaEditorDialog` 预览复用同一字体替换，
  同样按控件 `devicePixelRatioF()` 生成像素图及 DPR。超时或失败公式保留 `$...$` 源码并
  给出状态栏提示，不联网也不保存公式编辑状态；行内公式图片带运行时标记，
  避免被图片段落行高逻辑误判。
  公式资源名带每次预览唯一的 UUID 前缀，图片解析按 `PreviewMeta` 标记而非
  名称前缀区分公式与用户图片。单公式超时依赖 `QJSEngine::setInterrupted()`
  的协作式中断，若脚本卡在不可中断的原生调用中，worker 只能尽力中断，退出时
  `shutdown()` 的线程 join 也可能等待该调用返回。表格内公式以未缩放渲染尺寸
  为不可变基准，按单元格内容和页面宽度派生列宽：最小宽度测量把空格、CJK 表意
  文字及收尾标点（`，。、；：！？）】》` 等）之后视为可断点，开括号及其后续
  内容保持粘连；实时预览与导出都先扣除 `tableFrameOverhead()` 再计算列宽预算。
  空间不足时先按首选宽度压缩出列宽（以无公式内容的最小宽度为下限），再反推
  能容纳各列最小段的统一公式缩放比例；窗口与缩放变化后从基准重算，不写回源
  Markdown 或表格存储元数据。
- 外部 Markdown 的 PDF/打印/打印预览由 `Editor::prepareExternalOutputDocument()`
  从当前源码重新构建输出文档（`buildExternalMarkdownOutputDocument()`），
  使用当前预览字体、黑色打印文字色/中性边框色并同步复用公式渲染缓存，
  相对图片与公式图片仍按规范子树与预算校验并嵌入为 `QImage` 资源；随后
  套用与预览相同的段落/标题/代码块/图片段归一化、代码字体、脚本字体和
  列表标记字体（代码块与公式使用浅色打印配色），页面适配时对公式表格
  调用内容感知拟合，不经过只接受 `assets/` 的内部导出校验；公式失败/超限
  或读取/解析阶段被省略的图片会在导出前提示确认。
- 左侧 `Tree` 只显示一级活页本并强制保持折叠（不显示展开箭头），
  当前活页本的文档只在右侧 `Branch` 中显示与操作；结构固定为
  活页本 → 文档两级，文档下不能再挂文档，`Branch` 拖放只允许同级重排，
  “新建文档”和挂载/重新定位只作用于活页本。旧格式 2/3 索引若含
  文档嵌套文档，会在 `Diary::start()` 中按深度优先顺序扁平化到所属活页本，
  保留文档内容与外部链接并标记索引可保存。选中或恢复二级文档不会展开
  左侧活页本。
- 删除活页本会递归删除其下文档并解除外部挂载；删除内部文档或解除挂载
  外部文档只移除该文档自身及其 Guidance 链接元数据，不删除外部文件，
  也不会清理其他存活文档的外部状态。多选删除/「移动到…」只操作当前
  活页本的直接文档，仅改动索引中的父节点与顺序，不移动/重命名磁盘文件。
  相关回归测试见 `tests/test_external_docs.cpp`。

## 构建与测试

需要 Qt 6.10.3（Widgets、Svg、PrintSupport、GuiPrivate、Qml）
与 CMake ≥ 3.22。

推荐用 CMake 预设：把 `CMakeUserPresets.json.example` 复制为
`CMakeUserPresets.json`（已忽略，仅本机使用）并填入 Qt 前缀，然后：

```powershell
cmake --preset local-dev
cmake --build --preset local-dev
ctest --preset local-dev
```

已安装 `just` 时可简写为 `just build`、`just test`、`just clean`，Windows 与 Linux/WSL 上另有 `just run`；Linux/WSL 的 `just test` 按 CI 设置 `QT_QPA_PLATFORM=offscreen` 与 `GUIDANCE_REQUIRE_SYMLINK_TESTS=1`，`just run` 会从 CMake 缓存补齐 Qt 的 `bin` 目录到 `PATH`。
`CMakePresets.json` 中的 `dev`、`debug`、`package` 从环境变量
`QT_ROOT` 取路径（Linux/WSL 始终使用它们），`local-*` 用户预设仅在 Windows 继承它们并注入本机
路径；不指定生成器，Windows 使用 Visual Studio 多配置、Linux 使用
Unix Makefiles，可用 `CMAKE_GENERATOR` 改选 Ninja。构建目录为
`build/dev`、`build/debug`、`build/package`；`package` 开启
`GUIDANCE_DEPLOY_RUNTIME` 部署 Qt 运行时，开发预设不部署。Windows 版本资源
由 `resources/Guidance.rc.in` 按 `GUIDANCE_VERSION`（缓存变量，默认与当前
发布标签一致）生成；CI 在 `v*` 标签构建时自动传入去掉前缀 `v` 的标签版本，
该变量允许带 `-`/`+` 后缀（如 `0.1.3-beta.1`），CMake 取数字前缀写入
`project()` 版本与资源数值字段，发布前无需手动改 `.rc` 文件。各目标按需
预编译 Qt 模块头：`guidance_core` 只含 `<QtCore>/<QtGui>`，`guidance_ui`
含 Widgets/Svg/PrintSupport，`guidance_tests` 另含 `<QtTest>`；
`undohistory.cpp` 的私有头不进入预编译头。

不使用预设时：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DGUIDANCE_BUILD_TESTS=ON \
      -DCMAKE_PREFIX_PATH="<Qt prefix>"
cmake --build build
ctest --test-dir build --output-on-failure
```

Windows 本地也可用 MSVC 2022 + Ninja（需 Developer PowerShell 提供
`cl.exe` 环境）：

```powershell
cmd /c '"C:\...\vcvarsall.bat" x64 && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGUIDANCE_BUILD_TESTS=ON -DCMAKE_PREFIX_PATH="C:/Qt/6.10.3/msvc2022_64" && cmake --build build'
```

使用 Visual Studio 等多配置生成器时，构建加 `--config Release`，测试用
`ctest --test-dir build -C Release --output-on-failure`。

测试入口为 `guidance_tests`，`ctest` 名称同为 `guidance_tests`；
`test_main.cpp` 统一设置临时 `QSettings` 路径、启用
`QStandardPaths` 测试模式，并为每个套件把默认
`dataDirectory()` 指向新的临时目录（套件结束恢复），再断言测试可执行文件中的
`:/icons` 与 `:/media` 资源已链入（主程序的资源链接由构建/发布流程保证）。
`-functions` 枚举全部测试槽（当前 297 个），`-o file,txt` 为每个套件写单独
日志（`file.<SuiteName>.txt`）。通过 `ctest` 运行时，Windows 上的
Qt `PATH`、`QT_PLUGIN_PATH`、`QT_QPA_PLATFORM=offscreen`、
`QT_QPA_FONTDIR` 与 `QT_FORCE_STDERR_LOGGING` 由 `CMakeLists.txt`
从 `Qt6::qmake` 导入目标推导并写入 CTest 属性
（CMake ≥ 3.22），无需手动设置。Linux/WSL 上通过 `just test` 运行时由 `justfile` 设置同样的 offscreen 与严格符号链接开关（`QT_PLUGIN_PATH` 等其余项由 Qt 安装前缀自动解析）；直接运行 `ctest` 前需自行导出这两个变量。直接运行 `guidance_tests` 仍需 Qt 的
`bin` 在 `PATH`（或已部署目录）中，缺失时进程以
`0xC0000135`（DLL 未找到）退出。

已知环境性跳过（不计失败）：Windows 上无法创建符号链接时
相关用例 `QSKIP`；`writeJsonRestrictsPermissionsOnUnix` 在
非 Unix 平台跳过；原生剪贴板不可用时两个剪贴板用例跳过。
当前基线为 297 个槽中 286 通过、11 跳过（另有 QtTest 自动生成的
每套件 `initTestCase`/`cleanupTestCase`，不计入槽数）。
公式相关的功能测试通过 `FormulaRenderer::Testing::setRenderHook` 安装可控
渲染门闩：需要“仍在渲染”时阻塞任务，需要超时或取消时由生产 watchdog 设置
中断标志并等待门闩观察到该状态，不依赖真实 MathJax 计算速度或极短时间预算；
默认上限仅用于防止死锁。

符号链接用例默认在无权限环境中跳过。CI 的 Windows 与 Linux
测试步骤都设置 `GUIDANCE_REQUIRE_SYMLINK_TESTS=1`，此时创建
失败会直接 `QFAIL`，不再静默跳过。Windows 测试 helper 建链时
先带 `SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE`，所以开启
开发者模式后可先以普通权限跑严格模式验证：

```powershell
$env:GUIDANCE_REQUIRE_SYMLINK_TESTS = "1"
ctest --test-dir build --output-on-failure
```

普通权限下仍建不了链（未开开发者模式）时，再用管理员身份
打开终端并只运行上面的测试，不要以管理员身份运行 CMake
构建、编辑器或长期开发终端。

## 分支模型

- `main`：上游镜像，不直接开发、不合入（保持原样）。
- `test/alpha`：开发线。日常工作在它拉出的工作分支上进行，
  完成后合回 `test/alpha` 并删除工作分支。
- `test/beta`：beta/发布线，通过从 `test/alpha` cherry-pick 修复同步；
  预发布标签（如 `v0.1.0-beta.1`、`v0.1.0-beta.2`）指向该线提交。
- `master`：稳定发布线，通过同一组 cherry-pick 与 `test/beta` 保持内容
  同步（两边提交哈希不同）；稳定标签（如 `v0.1.0`）指向该分支提交，
  不作为日常开发线。
- 提交规范：`type(scope): summary`（英文小写类型），单个提交
  保持可编译、测试通过；重构类提交保持行为不变。
- 外部远程：`origin`（本仓库分叉）与 `upstream`
  （serial2007/Guidance），策略见 `docs/upstream.md`。

## CI 与发布

工作流按职责拆分：

- `.github/workflows/build.yml`：唯一承载 Windows/Linux 环境准备、
  缓存、Release 构建与测试的可复用工作流（`on: workflow_call`），
  输入 `package: boolean`（默认 `false`）控制是否追加打包与 artifact
  上传，Windows/Linux 配置细节全部只维护这一份。
- `.github/workflows/ci.yml`：分支 push（`branches: ["**"]`，不匹配标签）
  与 PR 的验证入口，调用 `build.yml` 且 `package: false`。
- `.github/workflows/release.yml`：`v*` 标签 push 与手动
  `workflow_dispatch` 的发布入口，调用 `build.yml` 且
  `package: true`。仅当 ref 为 `refs/tags/v*` 且为标签 push 或手动勾选
  `publish` 时运行 `publish` job（`permissions: contents: write`）：
  下载 artifacts、生成 `SHA256SUMS.txt`，再用 `gh release view/upload/create`
  幂等创建或更新 Release；标签含 `-` 时自动加 `--prerelease`。
  手动在分支上触发不会发布，只上传 artifacts 便于先验证打包。

平台细节（均在 `build.yml`）：

- Windows（必过）：`windows-latest` + MSVC + Qt 6.10.3
  （aqtinstall，缓存安装目录），Release 构建，`-DGUIDANCE_BUILD_TESTS=ON`，
  `ctest --output-on-failure`；运行时配置 Qt 的 `PATH`、
  `QT_PLUGIN_PATH` 与 `QT_QPA_PLATFORM=offscreen`。
- Linux（必过）：`ubuntu-latest` + Qt 6.10.3（aqtinstall）+
  `fonts-dejavu-core`、`ninja-build`、OpenGL/EGL
  开发包（`libgl-dev`、`libglx-dev`、`libopengl-dev`、`libegl-dev`）
  与 `libxkbcommon-dev` 等系统依赖，Ninja 构建，offscreen 运行。
  Qt6Gui 的 `WrapOpenGL` 依赖 `find_package(OpenGL)`，仅运行时
  `libgl1`/`libegl1` 不够：缺 `GL/gl.h`、`GL/glx.h` 与
  `libGL.so`/`libGLX.so`/`libOpenGL.so` 符号链接，configure 会报
  `Qt6Gui` 找不到；`Qt6GuiPrivate` 的 `FindXKB` 则需要
  `xkbcommon/xkbcommon.h` 与 `libxkbcommon.so`。发布打包时
  `linuxdeploy-plugin-qt` 会部署 xcb 平台插件 `libqxcb.so` 并解析其
  依赖，因此还显式安装 `libxkbcommon-x11-0` 及 `libxcb-cursor0`、
  `libxcb-icccm4` 等 xcb 运行库；offscreen 测试不会加载 xcb 插件，
  缺少这些库只会在发布打包阶段暴露。

发布产物（`release.yml` 的 `build` job 在标签/手动触发时生成；
打包逻辑在 `packaging/package-windows.ps1` /
`packaging/package-linux.sh` 中，`build.yml` 只传参调用，本地也可
以同样的参数做 dry-run）：

- Windows：`Guidance-<version>-windows-x64.zip`。在干净的暂存目录中
  复制传入的 `Guidance.exe`，重新运行
  `windeployqt --release --no-translations --no-opengl-sw
  --no-system-d3d-compiler --no-system-dxc-compiler
  --skip-plugin-types generic --include-plugins qoffscreen`
  （不打包 `build/Release` 里的测试程序与 PDB，也不带入当前许可声明未覆盖的
  Mesa 软件 OpenGL 与 D3D/DXC 编译器；保留 `qoffscreen` 平台插件供冒烟测试）；
  公式预览依赖的 `Qt6Qml`（及其 `Qt6Network` 依赖）会由 `windeployqt` 随 QML
  运行时一起部署。再复制 Visual Studio 的
  `Microsoft.VC143.CRT` 运行库，缺失时脚本直接报错。随后执行两层校验：
  ① 用 `dumpbin /dependents`（通过 `-VsRoot`、`vswhere` 或 `PATH` 定位）扫描
  staging 内所有 `.exe`/`.dll`，每个导入 DLL 必须位于 staging 内或
  `System32`/`System32\downlevel`，`api-ms-win-*`/`ext-ms-win-*` API-set
  契约由 Windows 加载器解析而跳过，缺失时报出引用者与 DLL 名；
  ② 在隔离的临时 HOME/TEMP 与 `QT_QPA_PLATFORM=offscreen` 下启动 staging 的
  `Guidance.exe`，8 秒内自行退出（含缺失 DLL/插件导致的启动失败）即打包失败，
  仍在运行则视为启动成功并终止进程。CI 用 7-Zip，本地无 7-Zip 时回退
  `Compress-Archive`。`windeployqt` 仍会为 Qt6Core 部署系统自带的约 36 KB
  `icuuc.dll` 转发器，但不包含 ICU 79 运行库与数据。脚本还按 `packaging/license-files.txt`
  把 `LICENSE`、`NOTICE`、`THIRD-PARTY-NOTICES.md`、本地第三方许可文件与
  `third_party/qt-6.10.3/` 的 Qt 官方 SBOM 复制到包内 `licenses/`，
  保持仓库相对路径以便 notices 内的链接在包内仍可解析，缺失或空文件
  时打包直接失败。
- Linux：`Guidance-<version>-linux-x86_64.AppImage` 与
  `Guidance-<version>-linux-x86_64.tar.gz`（AppDir 归档，含 `AppRun`）。
  使用固定版本并校验 SHA-256 的 `linuxdeploy`
  （`1-alpha-20251107-1`）与 `linuxdeploy-plugin-qt`
  （`1-alpha-20250213-1`），设置 `APPIMAGE_EXTRACT_AND_RUN=1` 使其在
  runner 上无需 FUSE 运行；`EXTRA_QT_MODULES=svg;` 与
  `EXTRA_PLATFORM_PLUGINS=libqoffscreen.so;`（仅用于不加载 xcb 的
  offscreen 冒烟测试，`AppRun` 与生成的 AppImage 均须运行至超时
  退出码 124）。打包分两阶段调用 `linuxdeploy`：第一阶段只部署
  可执行文件、Qt 插件与桌面集成（不传 `--exclude-library`，避免误删
  仍需部署的库），不生成 AppImage；随后删除无用的 Qt 翻译
  `usr/translations/`，并对候选运行库（`libXau`、`libXdmcp`、
  `libbrotlicommon`、`libbrotlidec`、`libbz2`、`libpng`）按 AppDir
  内剩余 ELF 的实际 `DT_NEEDED` 迭代裁剪：只删除没有任何剩余 ELF
  引用的库，并保护被保留符号链接的真实目标（例如 brotli 因
  `libQt6Network`（`Qt6::Qml` 依赖链）引用而保留）；只有某包的候选库
  全部被删时才删除其 Debian copyright 目录。第二阶段再把裁剪后的
  AppDir 打成 AppImage，且只对第一阶段实际删除的库传
  `--exclude-library` 并导出 `LINUXDEPLOY_EXCLUDED_LIBRARIES`，防止
  打包扫描依赖时重新加入；裁剪后、AppImage 输出后以及解包检查时断言
  实际删除的路径/库不存在且剩余 ELF 不再 NEEDED 它们，从而保证
  AppImage 与 `tar.gz` 都来自同一个裁剪后的 AppDir。打包前按同一清单把
  许可材料复制到 AppDir 的 `usr/share/doc/guidance/licenses/`，并把
  `/usr/share/common-licenses` 放入其 `common-licenses/` 子目录
  （linuxdeploy 为捆绑的系统库附带 Debian copyright，这些文件引用的
  完整文本由此补齐）；脚本还会对 AppDir、AppImage 与 `tar.gz`
  校验清单文件及 `common-licenses/` 仍然完整存在。
  Qt 6.10 预编译包面向
  Ubuntu 22.04+，`ubuntu-latest` 构建出的包最低 glibc 随 runner 版本
  变化；需要兼容更旧发行版时把 Linux 作业固定到较旧的 runner。
- `<version>` 在标签触发时为标签名（如 `v1.0.0`），手动在分支触发时
  为 `dev-<短提交>`。
- 发布包未签名：Windows 可能出现 SmartScreen 提示，AppImage 也未附带
  GPG 签名。

配置要点：

- Qt 6.10 起 Linux 桌面架构名为 `linux_gcc_64`，但 aqtinstall
  仍解压到 `<outputdir>/<version>/gcc_64`（见其 `metadata.py`
  的 `get_arch_dir_name`）；因此 `aqt install-qt` 传
  `linux_gcc_64`，Windows 与 Linux 安装步骤都不需要 `--modules`：Qt
  Declarative/Qml 属于 aqt 的 base desktop archives（`aqt list-qt ...
  --archives` 中的 `qtdeclarative`），`aqt list-qt ... --modules` 并不
  列出它；安装或命中缓存后都断言 `Qt6Qml` 运行时存在，缺失时直接失败。
  而 `CMAKE_PREFIX_PATH` / `PATH` /
  `QT_PLUGIN_PATH` 使用 `gcc_64`。aqt 版本过低会报
  `packages ['qt_base'] were not found`。Windows 架构参数
  `win64_msvc2022_64` 不变，但 aqt 解压目录是
  `<version>\msvc2022_64`（`get_arch_dir_name` 去掉 `win64_` 前缀，
  Qt ≥ 6.8 的布局），所以 `CMAKE_PREFIX_PATH` / `PATH` /
  `QT_PLUGIN_PATH` 必须用 `msvc2022_64`；workflow 在 Windows 的
  `Resolve Qt root` 步骤把它一次性导出为 `QT_INSTALL_DIR`，其余
  步骤只引用该变量，目录名只出现一处。
- Windows 测试步骤额外设置两个环境变量：`QT_QPA_FONTDIR=C:\Windows\Fonts`
  与 `QT_FORCE_STDERR_LOGGING=1`。Windows 的 offscreen 插件使用
  `QFreeTypeFontDatabase`，只扫描 `QT_QPA_FONTDIR` 或 `<Qt>/lib/fonts`；
  aqt 安装的 Qt 不含字体，不指定时 `QFontInfo::pixelSize()` 返回 -1，
  等宽/CJK 间距用例无法测量而失败。Qt 6.10 的 `QPlainTestLogger`
  在 Windows 上默认把结果写到 `OutputDebugStringA`，只有强制
  stderr 日志后 `ctest --output-on-failure` 才能看到 `PASS/FAIL`。
- 两个作业的 `QT_ROOT` 都在 checkout 后的 `Resolve Qt root`
  步骤中由 `RUNNER_TEMP` 计算并经 `GITHUB_ENV` 导出：`runner`
  上下文在作业级 `env` 不可用，写在那里会导致整个 workflow
  被 GitHub 拒绝（`Unrecognized named-value: 'runner'`）。缓存
  路径直接使用步骤级 `${{ runner.temp }}`（与 `QT_ROOT` 指向
  同一目录）。因为 `GITHUB_ENV` 的写入对步骤级 `env:` 的表达式
  不可见，Windows 的 `QT_PLUGIN_PATH` 在 `Test` 步骤的脚本内
  基于 `QT_INSTALL_DIR` 设置，而不是写在步骤级 `env:` 里。
- 依赖缓存用 `actions/cache/restore@v5` + `actions/cache/save@v5`
  拆成两步，而不是单个 `actions/cache@v5`：后者的上传发生在作业
  结束的 post 阶段，且只在作业成功时执行，任何 configure/build/test
  失败都会丢掉刚下载的 Qt，重跑又要从头开始。
  现在安装步骤紧跟一个 save 步骤，条件都是
  `steps.<id>.outputs.cache-matched-key == ''`（未命中才安装、才保存）；
  save 步骤设 `continue-on-error: true`，避免多个分支同时冷启动时
  “Cache already exists” 把作业判失败。缓存 key 固定为
  `qt-<version>-<platform>-<arch>-vN`，
  不带 `restore-keys`：key 已包含版本、平台与架构，近似命中只可能
  是主动失效的（可能损坏的）旧内容，或版本升级后不该静默复用的
  内容；需要强制刷新时把 `vN` 加一。`build.yml` 被 CI 与 Release
  共用，因此两条线的缓存 key 也共用。
- action 版本：`actions/checkout@v6`、`actions/cache@v5`、
  `actions/upload-artifact@v7`、`actions/download-artifact@v8`
  （当前各主版本均运行于 node24；v4 系是 node20，会被强制升级
  运行并产生弃用警告）。
- 快速验证发布流程：在分支上手动运行 `Release` workflow 且不勾选
  `publish`，或向 `origin` 推送 `v*` 标签（预发布标签打在 `test/beta`，
  稳定标签打在 `master`，不触碰 `main`/`upstream`）。本地如已安装 `actionlint`
  可先检查全部 workflow；`lint.yml` 仍会在 CI 中复核。

`.github/workflows/lint.yml`（必过）：`ubuntu-latest` 上运行
`raven-actions/actionlint`（actionlint 固定 1.7.12，启用
shellcheck、关闭 pyflakes），检查全部工作流文件。独立成文件是因为
无效的工作流会被整份拒绝，写在其内部的 lint 作业同样不会运行。
本地推送前可安装 `actionlint`（`winget install --id
rhysd.actionlint -e`，新开终端生效）后在仓库根目录直接执行
`actionlint`；Windows 本地无 shellcheck 时会跳过 bash 片段检查。

## vendored 代码规则

`third_party/qmarkdowntextedit` 只允许保留
`PATCHES.md` 记录的最小钩子（高亮器虚函数与创建工厂）。
任何新的本地改动必须同时更新 `PATCHES.md`；升级 vendored
版本时按其中步骤重放。应用侧行为放在
`src/ui/guidance_highlighter.*`，不要再写回 vendored 目录：
CJK 间距经 `applyMonoSpacing` 钩子，代码格式的字号/等宽
经 `GuidanceMarkdownHighlighter::refreshTextFormats()`
在 vendored `initTextFormats()` 之后回填格式表。

## 构建警告基线

全新 Release 构建（MSVC `/W4`）当前输出 7 条警告、0 错误，
均为既有存量（头文件实现与 vendored 上游代码中同名变量），
不属于新增代码。基线清单：

- `src/ui/editor.cpp:797` C4458 `scale` 隐藏成员；
- `src/ui/office.cpp:573` C4458 `data` 隐藏成员；
- `src/ui/writing_page.cpp:1892/:1899` C4458 `data` 隐藏成员；
- `third_party/qmarkdowntextedit/markdownhighlighter.cpp:2263`
  C4456 `i` 隐藏先前局部声明；
- `third_party/qmarkdowntextedit/qmarkdowntextedit.cpp:1194/:1201`
  C4456 `pos` 隐藏先前局部声明。

新增代码不得增加该清单；清理存量警告时同步更新本节。CI
与本地一致，不使用 `/WX`。

## 仓库卫生

- `.gitignore` 覆盖 `build/`、`.vs/`、`.vscode/`、
  `CMakeUserPresets.json`、`diary.corrupt-*.json`、
  `*.before-*.json`、本地数据目录与 MSVC 构建产物；
  `.gitattributes` 标记二进制资源。
- 已确认无构建产物、备份或临时文件被跟踪
  （`git ls-files` 检查）。用户数据（如 `~/.Guidance`）不进仓库。
- 中文文档使用无 BOM 的 UTF-8；修改测试/警告基线时同步
  `README.md`、`AGENTS.md` 与本文件，警告行号以实际 `/W4` 构建输出为准。
- 许可合规：保留上游 serial2007/Guidance 的 MIT 版权与许可声明
  （`NOTICE`、`THIRD-PARTY-NOTICES.md`）；新增或升级第三方组件、图标时
  同步更新 `README.md`、`THIRD-PARTY-NOTICES.md` 与
  `packaging/license-files.txt`，确保发布包携带对应许可材料。
