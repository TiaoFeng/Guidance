# 上游修复吸收跟踪（upstream/main）

本文件跟踪 `upstream/main` 中尚未进入本仓库（开发线 `test/alpha`）的提交，
记录每个提交是否适用于本地已有功能、是否已吸收以及对应的本地回归测试。
目标：**本地已有功能上不再残留上游已经修复的缺陷**；上游新增功能按需挑选，
不在范围内的功能在表中显式标为「范围外」，不视为遗漏修复。

## 基线

- 共同祖先：`4da01768bf`（Initial commit）。
- 最近一次审计：`upstream/main` = `a2597c9`（69 个提交不在本地），工作线 `test/alpha`。
- 审计命令：

  ```powershell
  git log --reverse --format="%h|%ad|%s" --date=short upstream/main ^test/alpha
  ```

- 状态定义：

  | 状态 | 含义 |
  | --- | --- |
  | `已移植` | 适用于本地已有功能的修复已落地，并有本地回归测试覆盖 |
  | `部分移植` | 同一提交内的修复/功能已吸收一部分，其余部分待审或属新功能 |
  | `待移植` | 适用于本地已有功能、尚未吸收的修复 |
  | `待审` | 提交较大或含本地没有的上游内部依赖，需拆分 hunk 后再判断 |
  | `范围外` | 上游新增功能，本地没有对应功能；本轮不处理，未来如引入再评估 |
  | `本地已存在/不适用` | 本地已有等价实现、实现路线不同或该问题在本地不存在 |
  | `文档忽略` | 技能、许可、文档、纯测试基础设施等不影响程序行为的提交 |

- 维护流程：每次新增上游提交时只审计增量行；移植在按模块拉出的
  `test/alpha` 工作分支上完成，先写本地回归测试，再提交、合回
  `test/alpha` 并删除工作分支；提交说明注明来源提交号与本地落位模块
  （与 `docs/upstream.md` 的合并策略一致）。

## 第一阶段完成记录

| 工作分支（已合回并删除） | 提交 | 本地化测试 | 对应上游探针 |
| --- | --- | --- | --- |
| `phase1/tests-editor-paragraph` | `e4dcca8` | `EditorTests::bodyParagraphSpacingSurvivesEditingAndRoundTrip` | `body-line-probe` |
| `phase1/tests-editor-format` | `866ff2e` | `EditorTests::styleTogglesAtSelectionBoundariesAndMixedSelections` | `style-shortcut-probe` |
| `phase1/tests-markdown-tablegrid` | `f86d00d` | `MarkdownDocumentTests::tableBordersFormSingleCollapsedGrid` | `table-grid-probe` |
| `phase1/tests-editor-outline` | `7a15f54` | `EditorTests::outlineShowsHierarchyAndAlignsJumpsToTop` | `outline-pane-probe`（富文本子集） |
| `phase1/docs-upstream-tracking` | 本文件所在提交 | - | - |

## 上游提交审计表

### P0 崩溃 / 数据丢失

| 提交 | 主题 | 类型 | 状态 | 本地模块/落位 | 回归测试/备注 |
| --- | --- | --- | --- | --- | --- |
| `955f809` | 修复从最近的文件切换时语法标记导致的崩溃，改进长文编辑与排版 | 修复+特性 | 待审 | `src/ui/editor.cpp`、`src/ui/writing_page.cpp`、`src/core/markdown.h` | 崩溃路径依赖上游最近文件页+语法检查，本地无此路径；需确认长文高亮/源码历史部分是否适用 |

### P1 既有功能缺陷修复

| 提交 | 主题 | 类型 | 状态 | 本地模块/落位 | 回归测试/备注 |
| --- | --- | --- | --- | --- | --- |
| `50f4b44` | 修复中英文混排行距，优化等宽排版并完善 Windows 部署与文档导航 | 修复+特性 | 部分移植 | `src/ui/editor.cpp`、`src/core/markdown.h`、`src/core/document.cpp` | 本地 CJK 派生状态路线不同；部署/文档/公式部分范围外；混排与段落处理需逐项对照 |
| `8b184ac` | 支持块光标、反色选区和改写模式，修复混排显示与私密词条恢复 | 特性含修复 | 待审 | `src/ui/writing_page.cpp`、`src/ui/editor.cpp`、`src/core/monometrics.h` | 本地块光标仅调光标宽度；块内测宽、选区格式保留等待评估，私密词条范围外 |
| `e241fad` | 稳定正文混排与增删换行时的行距，修复撤销误选和行尾加粗解析 | 修复 | 部分移植 | `src/ui/writing_page.cpp`、`src/ui/editor.cpp`、`src/core/markdown.h` | `e4dcca8` 修复空段落 Return 与段距；撤销选区、行尾加粗待审 |
| `88092eb` | 加快词典启动和正文编辑，支持表格行列拖动、自适应与整表对齐 | 特性含修复 | 待审 | `src/ui/writing_page.cpp`、`src/ui/editor.cpp`、`src/core/markdown.h` | 表格对齐/行高拖动/内容自适应属新功能；选区颜色、IME、公式相关修复需分离 |
| `fbb142d` | 超链接和复选框修复 | 修复+特性 | 待移植 | `src/ui/writing_page.cpp`、`src/ui/editor.cpp`、`src/ui/office.cpp` | 任务复选框交互、源码图片单击打开、状态栏链接地址；本地需先核对现有链接/任务列表行为 |
| `2da137f` | 支持按选区删除表格整行、整列或整表，并记住光标闪烁设置 | 特性含修复 | 待移植 | `src/ui/editor.cpp`、`src/ui/office.cpp` | 光标闪烁偏好持久化修复适用（本地结构与上游修复前一致）；表格选区删除行列属新行为 |
| `a45debe` | 保留 Markdown 制表符，修复选区边界样式切换并转换输入标记 | 修复+特性 | 部分移植 | `src/ui/editor.cpp`、`src/ui/formatting.cpp`、`src/core/markdown.h`、`src/core/document.h` | `866ff2e` 完成选区边界/混合选区/受保护代码与表格列；输入自动转换、制表符、撤销选区待审 |
| `f8f4f65` | 跨混合选区应用格式、继承样式字号并查找词条标题 | 修复+特性 | 部分移植 | `src/ui/formatting.cpp`、`src/ui/editor.cpp`、`src/core/document.h`、`src/core/markdown.h` | `866ff2e` 完成混合选区统一/取消与按钮状态；继承字号、跨文件查找待审/范围外 |
| `f789699` | 缩放后保留粘贴字号并让列表标记跟随首字符 | 修复+特性 | 待审 | `src/core/document.h`、`src/ui/editor.cpp`、`src/core/markdown.h` | 缩放粘贴字号换算与列表标记字体适配本地已有派生状态机制，需对照本地实现 |
| `161b130` | 粘贴文本只设置行高时保留默认段间距 | 修复 | 已移植 | `src/ui/writing_page.cpp` | `e4dcca8`；`EditorTests::bodyParagraphSpacingSurvivesEditingAndRoundTrip`（粘贴后恢复默认 bottom margin 与可见段距） |
| `1839eb9` | 制表符按字体对齐并稳定跨段落类型混排行 | 修复 | 待审 | `src/ui/writing_page.cpp`、`src/core/markdown.h`、`src/core/monometrics.h` | 本地 CJK 度量路线不同，需对照重实现 |
| `64382ab` | 首次绘制前按编辑范围恢复整段文字基线 | 修复 | 待审 | `src/ui/writing_page.cpp` | 本地基线/布局机制不同，需先复现再评估 |
| `7d08ef7` | 锁定格式刷跨视图保持且链接跟随延后 | 修复 | 待审 | `src/ui/office.cpp`、`src/ui/editor.cpp` | 本地有格式刷；跨视图锁定与指示器需对照本地实现 |
| `a2597c9` | Ctrl 点击按下/释放配对并在真实选区后应用格式刷 | 修复 | 待移植 | `src/ui/writing_page.cpp`、`src/ui/editor.cpp`、`src/ui/office.cpp` | 本地已安装 Ctrl+点击打开链接与格式刷，修复点明确；需补回归测试 |
| `fdd9cda` | 大纲跳转对齐到所选标题首行 | 修复 | 已移植 | `src/ui/editor.cpp`（`goToHeading`） | `7a15f54`；`EditorTests::outlineShowsHierarchyAndAlignsJumpsToTop`（富文本视图；源码大纲同步未做） |

### P2 行为修复（需要本地化重设计或部分适用）

| 提交 | 主题 | 类型 | 状态 | 本地模块/落位 | 回归测试/备注 |
| --- | --- | --- | --- | --- | --- |
| `553c507` | 初始大改：公式/MathJax 基建与共享模块调整 | 特性含修复 | 待审 | `src/core/markdown.cpp`、`src/core/document.cpp`、`src/ui/editor.cpp`、`src/core/undohistory.cpp` | 本地无公式/MathJax；仅共享 Markdown/撤销/树相关修复可抽取 |
| `db80be7` | 公式编辑增强、语法检查、raw code 与等宽度量 | 特性含修复 | 待审 | 同上 + `src/core/monometrics.h` | 主要范围外；仅等宽/编辑器共享修复值得对照 |
| `677d3c2` | 完善 Markdown 编辑与排版，迁移词条存储并新增最近文件页 | 特性含修复 | 部分移植 | `src/core/markdown.cpp`、`src/ui/editor.cpp`、`src/ui/writing_page.cpp` | `f86d00d` 吸收表格折叠网格（`table-grid-probe`）；存储迁移/最近文件页/源码样式/公式均范围外或需拆分评估 |
| `0d7e407` | 仅在首次创建配置时写入默认值，保留缩放、字体和布局设置 | 修复 | 本地已存在/不适用 | - | 本地按 `value(key, 默认值)` 读取，启动不写默认配置，问题不存在 |
| `07bb076` | 支持 EPUB 导入导出、网页导入和词条递归删除，完善链接与图文编辑 | 特性含修复 | 待审 | `src/ui/editor.cpp`、`src/ui/writing_page.cpp`、`src/core/markdown.h` | EPUB/网页导入/递归删除范围外；浮动图片、字体回退、颜色转换、链接文字排版等修复可参考 |
| `0c54d4e` | 读取词典和创建回滚副本时并行初始化拼音排序规则 | 性能 | 待移植 | `src/ui/tree.cpp` | 本地启动排序预热；可直接参考小范围改动 |
| `5e4a71d` | Linux 使用 gio 打开本地链接 | 修复(平台) | 待移植 | `src/ui/writing_page.cpp` 等本地链接打开处 | 保留 `#page=` 片段；需确认本地本地链接策略后移植 |
| `f13480c` | 独立 `---` 转为可撤销水平线并在保存时保留 | 特性含修复 | 待审 | `src/core/markdown.h`、`src/core/document.cpp`、`src/ui/editor.cpp` | 水平线功能本地未做（范围外）；通用的 `cloneDocument` 空首段格式修复可抽取 |
| `54c6fae` | CSS 样式随存活源文本跨编辑/粘贴/撤销迁移 | 修复 | 待审 | `src/ui/guidance_highlighter.*`、`src/core/markdown.h` | 本地无上游 `sourceformat`/`sourcestyles` 机制，需重设计 |
| `cdd0a9d` | 查找替换限定选区/词条、中序遍历与回绕提示 | 特性含修复 | 待审 | `src/ui/office.cpp`、`src/ui/editor.cpp` | 本地只有当前文件查找；选区范围与回绕提示可评估，跨文件查找范围外 |
| `5009c09` | 查找替换同时匹配简繁中文且独立于大小写 | 特性 | 范围外 | `src/ui/office.cpp` | 新增简繁转换表与搜索选项，本地未做；若引入按需评估 |
| `83c91a6` | Markdown 段落锚点跳转与每窗口视图历史 | 特性含修复 | 待审 | `src/core/markdown.h`、`src/ui/editor.cpp` | 视图历史范围外；段落锚点可作为独立功能评估 |
| `63ce899` | 键盘/IME 输入时识别已有正文前的 Markdown 块前缀 | 修复 | 待审 | `src/ui/editor.cpp`、`src/core/markdown.h` | 本地仅在空行整行前缀按空格时转换（`Editor::eventFilter`），属既有行为扩展，需评估是否纳入 |
| `c0294af` | notebook/活动窗口 CLI、可重复格式工具、可点击模式指示 | 特性 | 待审 | `src/ui/office.cpp`、`src/ui/editor.cpp` | CLI/模式指示范围外；可重复格式工具可选择性引入 |
| `13e1ed3` | 菜单高度与导航箭头在模式指示变化时保持稳定 | 修复(UI) | 本地已存在/不适用 | - | 本地无模式指示角落控件，问题不存在 |
| `acd4553` | 点击/全选保持视图不滚动、微小抖动不启动选区、光标历史并入前进/后退 | 修复+特性 | 待审 | `src/ui/office.cpp`、`src/ui/editor.cpp`、`src/ui/writing_page.cpp` | 本地无视图历史；点击/全选与选区抖动修复需先本地复现 |
| `50a38df` | 只读/源码视图保持导航与定位可用，表格 Tab 导航前置 | 修复 | 待审 | `src/ui/editor.cpp`、`src/ui/office.cpp` | 本地无只读视图；源码导航/表格 Tab 行为可单独评估 |

### P3 新功能 / 范围外

| 提交 | 主题 | 类型 | 状态 | 本地模块/落位 | 回归测试/备注 |
| --- | --- | --- | --- | --- | --- |
| `77db7c1` | Windows 打开本地 PDF 保留 `#page=N` 并增加课程审阅技能 | 特性 | 范围外 | - | 本地无 PDF 页码链接 |
| `3acc5bd` | 多笔记本、共享最近记录与可读相对链接 | 特性 | 范围外 | - | 本地未做多笔记本/最近文件页 |
| `acf613a` | 多窗口按文件加锁与只读刷新、统一词条树显示并整理菜单栏 | 特性 | 范围外 | - | 本地没有多窗口/只读视图 |
| `48e0c64` | 按窗口宽度自动折叠词条栏与大纲、F11/F12 | 特性 | 范围外 | - | 本轮不引入新功能 |
| `fae5c7c` | 导航后保持手动只读/树状态、最近记录相对链接、面板控件对齐 | 特性 | 范围外 | - | 依赖多窗口/最近文件功能 |
| `38a5106` | 只读视图刷新后锚定可见文本 | 修复 | 范围外 | - | 本地无只读视图 |
| `aa02f22` | Ctrl+方向键按中/日文词语移动与选择 | 特性 | 范围外 | - | 本轮不引入新功能 |
| `f3d09ac` | Okular 风格中键拖拽缩放 | 特性 | 范围外 | - | 本轮不引入新功能 |
| `312a86c` | 文件级/全局段落默认值 | 特性 | 范围外 | - | 本轮不引入新功能 |
| `b43fe67` | 搜索可选包含私密词条并在私密分支默认包含 | 特性 | 范围外 | - | 本地无私密视图 |
| `8018d6d` | 未开启私密视图时跨窗口隐藏私密分支 | 特性 | 范围外 | - | 本地无私密视图 |
| `4202cbd` | GCC/Clang Release 默认 `-O3` | 构建 | 本地已存在/不适用 | `CMakeLists.txt` | 本地未覆盖默认 Release 优化选项，已是 `-O3` |
| `956bbf2` | 重新打开词条/独立文件时恢复视图历史锚点 | 特性 | 范围外 | - | 本地无视图历史 |
| `401fbae` | 共享格式/布局/公式加载/保存提示代码的重构 | 重构 | 范围外 | - | 本地分层结构不同 |
| `3e80b5b` | 探针一次构建、每个用例独立 CTest 进程 | 测试/构建 | 范围外 | - | 本地已有 Qt Test 套件与 CTest，不移植探针构建方式 |
| `99eab4f` | 跨文件搜索时切换词条保持当前搜索表示 | 修复 | 范围外 | - | 本地无跨文件搜索 |
| `e15c244` | 回归探针：选区底色、跨窗口隐私、块间距 | 测试 | 范围外 | - | 仅探针基础设施与上游专属功能 |
| `8190250` | 分数缩放下滚动时水平线粗细稳定 | 修复 | 范围外 | - | 本地无水平线块 |
| `ba6412c` | 重绘水平线时遵守文本边距并验证整条线 | 修复 | 范围外 | - | 本地无水平线块 |

### 文档 / 技能 / 许可（忽略）

| 提交 | 主题 | 类型 | 状态 | 本地模块/落位 | 回归测试/备注 |
| --- | --- | --- | --- | --- | --- |
| `e63fff4` | 课程措辞优先、按原页核对习题答案 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `0f99e0d` | 每道题先给完整题干、记录大纲对齐 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `6872c75` | 习题标签留在小节标题、使用原题号 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `19f2cfb` | 题干加粗、题间保留一个空行 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `e0c0fda` | 复习题以老师布置为准（全网络习题除外） | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `b54c98e` | 不复习的作业保留目录链接 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `042f048` | 复习笔记以课件为准、不动习题区 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `de0333f` | 私密笔记本编辑范围、核对原文引用 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `b7810a1` | 百科词条展开与居中图注说明 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `2b60651` | 保留原标题与连续百科文章 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `e054a1e` | 引文留在指定章节、不新增标题 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `5e25200` | 简繁转换限定来源、保留链接 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `d9dadcd` | 跨笔记本移动与验证说明 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `aab2cca` | 居中多行布局保留单图引用 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `6dae33e` | 检查可执行补救、扩展词条时保留用户批注 | 技能 | 文档忽略 | - | 仅 `skills/` 内容 |
| `120ef3c` | 上游改用 MIT 许可并补充组件/图标许可 | 许可 | 本地已存在/不适用 | `NOTICE`、`THIRD-PARTY-NOTICES.md` | 本地已保留上游 MIT 声明并补充自身许可体系 |
| `5a036b5` | 内置图标与嵌入代码分开归属 | 许可 | 本地已存在/不适用 | `THIRD-PARTY-NOTICES.md` | 本地已有第三方声明体系 |

## 上游探针本地化状态

上游 `tests/probes/*.cpp` 是独立 `run()` 探针程序，依赖上游单体结构和
`tests/probe.h`；本地化时改写为 `guidance_tests` 套件中的 Qt Test 用例，
只覆盖本地已有功能。

已转换（第一阶段）：

| 上游探针 | 本地测试 | 本地模块 | 覆盖说明 |
| --- | --- | --- | --- |
| `body-line-probe` | `EditorTests::bodyParagraphSpacingSurvivesEditingAndRoundTrip` | `src/ui/writing_page.cpp`、`tests/test_editor.cpp` | 段落间距、Return/Backspace/Delete 合并撤销、连续空段、粘贴只设行高、显式紧凑段距保留；单换行/IME 字体等上游新语义未照搬 |
| `style-shortcut-probe` | `EditorTests::styleTogglesAtSelectionBoundariesAndMixedSelections` | `src/ui/editor.cpp`、`src/ui/editor.h`、`tests/test_editor.cpp` | 加粗/斜体/下划线/删除线边界、混合选区统一与取消、受保护代码/行内代码/对象、反向选区、折叠光标、表格整列 |
| `table-grid-probe` | `MarkdownDocumentTests::tableBordersFormSingleCollapsedGrid` | `src/core/markdown.cpp`、`tests/test_markdown_document.cpp`、`tests/test_assets_export.cpp` | 折叠边框格式、渲染后单条连续黑线；公式/图片单元格未纳入 |
| `outline-pane-probe` | `EditorTests::outlineShowsHierarchyAndAlignsJumpsToTop` | `src/ui/editor.cpp`、`tests/test_editor.cpp` | 标题层级缩进、tooltip、点击跳转置顶、空文档占位；折叠/源码大纲未纳入 |

后续候选批次（待评估优先级）：

- `history-probe`：撤销/重做上限、跨词条隔离、源码历史隔离、表格单元格撤销；
  本地已有 `test_mono_undo` 大量覆盖，需先列缺口。
- `inline-exit-probe`：行内代码多路径退出与转换。
- `markdown-clipboard-probe`：富文本复制/粘贴往返与剪切（裁剪上游纯 Markdown/公式部分）。
- `default-css-probe`：默认样式往返不泄漏 CSS、字号重置（裁剪公式/纯 Markdown 部分）。
- `line-stability-probe`：编辑/IME/格式切换时基线稳定（本地已有部分 CJK 派生状态测试）。

已判定范围外（本地无对应功能，未来引入时再评估）：
公式类 `formula-*` / `inline-formula-align-probe` / `grammar-columns-probe`、
`epub-probe`、`archive-probe`、`web-import-probe`、`recent-probe`、`private-*`、
`multi-window-probe`、`view-history-probe`、`pure-markdown-probe`、
`paragraph-default-probe`、`typed-markup-probe`、`untitled-probe`、
`migration-probe`、`copy-move-entry-probe`、`recursive-delete-probe`、
`selection-painter-probe`、`file-style-probe`、`source-format-probe`、`link-navigation-probe`、
`autosave-*-probe` 等。

部分可本地化、已有本地测试覆盖但尚未转成独立探针用例的：
`search-probe`、`table-column-width-probe`、`table-spacing-probe`、
`markdown-file-mode-probe`、`source-style-probe`、`list-marker-product-probe`、
`list-size-probe`、`color-tools-probe`、`format-painter-probe`、`cjk-edit-probe`、
`cjk-product-probe`、`zoom-cjk-formula-probe`、`heading-spacing-probe`、
`clipboard-image-probe`、`fitimg-probe`、`preferences-default-probe`、`options-actions-probe`。
