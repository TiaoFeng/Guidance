# 开发说明（Guidance）

## 目录结构

源码按模块分层，依赖方向单向：`app → ui → storage ↔ core`，
`core` 不反向包含 UI；`monometrics.h` 保持纯度量，不依赖
QtWidgets。

```
src/
  app/
    main.cpp                  # 参数解析、资源初始化、启动
    diary_window.{h,cpp}      # Diary 主窗口（对话框与 UI 调度）
  core/
    preferences.{h,cpp}       # preferences()/dataDirectory()/样式初始化、
                              #   MonoMetrics::codeFontFor()
    path_utils.{h,cpp}        # 路径规范化、目录包含检查、外部 URL 策略
    monometrics.h             # 纯 CJK 度量（仅头文件，无应用依赖）
    undohistory.{h,cpp}       # 撤销栈裁剪、applyWithoutUndo
                              #   （Qt 私有头隔离在 undohistory.cpp）
    markdown.{h,cpp}          # Markdown 读写、表格约束、图片名编解码
    document.{h,cpp}          # RichDocument 元数据与 HTML 往返
    image_utils.{h,cpp}       # 图片解码上限、GuidanceDocument、导出校验
                              #   与嵌入、剪贴板 data: 图片、MIME
    entry_files.h             # 词条命名、分配、备份排序与恢复辅助
  storage/
    diary_store.{h,cpp}       # DiaryStore：索引/词条读写、备份与恢复
    assetrefs.{h,cpp}         # 素材引用收集与清理
  ui/
    writing_page.{h,cpp}      # WritingPage（拖拽、表格/图片、CJK 派生状态）
    editor.{h,cpp}            # Editor（模式切换、序列化去抖、操作接线）
    office.{h,cpp}            # 菜单/工具栏/搜索/导出/格式同步
    formatting.{h,cpp}        # Formatting 对话框与格式操作
    tree.{h,cpp}              # Entry/Tree/Branch/Alphabet、恢复选择
    guidance_highlighter.{h,cpp}
                              # 应用侧源码高亮子类（承接 vendored 钩子）
tests/
  test_main.cpp               # 临时 QSettings、资源校验、依次运行各套件
  test_support.h              # 共享 fixture（临时目录、RestoreDir 等）
  test_core.cpp               # URL/路径/图片解码/JSON 权限等核心边界
  test_markdown_document.cpp  # Markdown 与富文本元数据往返
  test_mono_undo.cpp          # CJK 等宽度量与撤销栈
  test_assets_export.cpp      # 素材清理与导出校验
  test_editor.cpp             # 编辑器粘贴/孤行选择/序列化去抖
  test_search_tables.cpp      # 查找替换与表格宽度
  test_storage_recovery.cpp   # DiaryStore、备份与损坏恢复
  test_naming.cpp             # 词条命名与分配
third_party/qmarkdowntextedit/
  PATCHES.md                  # vendored 本地补丁清单与升级重放步骤
```

`guidance_core` 静态库编译 `core`/`storage`/`ui` 与 vendored
qmarkdowntextedit 源码（只编译一次），主程序与测试共用同一库；
Qt 资源经 `guidance_res` OBJECT 库链接，避免静态库吞掉 `.qrc`
初始化。`windeployqt` 只挂在 `Guidance` 可执行目标上。

## 构建与测试

需要 Qt 6.10.3（Widgets、Svg、PrintSupport、GuiPrivate）、ICU
与 CMake。

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DGUIDANCE_BUILD_TESTS=ON \
      -DCMAKE_PREFIX_PATH="<Qt prefix>;<ICU prefix>"
cmake --build build
ctest --test-dir build --output-on-failure
```

Windows 本地参考（MSVC 2022 + Ninja，已验证）：

```powershell
cmd /c '"C:\...\vcvarsall.bat" x64 && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGUIDANCE_BUILD_TESTS=ON -DCMAKE_PREFIX_PATH="C:/Qt/6.10.3/msvc2022_64;<conda ICU prefix>" && cmake --build build'
```

测试入口为 `guidance_tests`，`ctest` 名称同为 `guidance_tests`。
`-functions` 会枚举全部套件的测试槽（全部 101 个，与拆分前
 `security_tests` 的集合一致）；`-o file,txt` 为每个套件写单独
 日志（`file.<SuiteName>.txt`）。`test_main.cpp` 统一设置临时
 QSettings 路径，并断言 `:/icons` 与 `:/media` 资源存在。

已知环境性跳过（不计失败）：Windows 上无法创建符号链接时
相关用例 `QSKIP`；`writeJsonRestrictsPermissionsOnUnix` 在
非 Unix 平台跳过。本地基线为 101 个槽中 94 通过、7 跳过
（另含每套件 `initTestCase`/`cleanupTestCase`）。

## 分支模型

- `main`：上游镜像，不直接开发、不合入（保持原样）。
- `test/alpha`：开发线。日常工作在它拉出的工作分支上进行，
  完成后合回 `test/alpha` 并删除工作分支。
- `refactor/phase3-modular`：第三阶段（模块化、测试拆分、CI、
  仓库卫生）工作分支，自 `test/alpha`（`37a6618`）拉出，已合回
  `test/alpha` 并删除（tip `177ce31` 在合并历史中）；不合入
  `main`、不重写历史。
- 提交规范：`type(scope): summary`（英文小写类型），单个提交
  保持可编译、测试通过；重构类提交保持行为不变。
- 外部远程：`origin`（本仓库分叉）与 `upstream`
  （serial2007/Guidance），策略见 `docs/upstream.md`。

## CI

`.github/workflows/ci.yml`：

- Windows（必过）：`windows-latest` + MSVC + Qt 6.10.3
  （aqtinstall，缓存安装目录）+ ICU（vcpkg `icu:x64-windows`，
  缓存 `installed`），Release 构建，`-DGUIDANCE_BUILD_TESTS=ON`，
  `ctest --output-on-failure`；运行时配置 Qt/ICU 的 `PATH`、
  `QT_PLUGIN_PATH` 与 `QT_QPA_PLATFORM=offscreen`。
- Linux（必过）：`ubuntu-latest` + Qt 6.10.3（aqtinstall）+
  `libicu-dev` + `fonts-dejavu-core`，offscreen 运行。

runner 镜像的两个坑（首次运行已踩）：

- Windows 的 `windows-latest` 自带 vcpkg 于 `C:\vcpkg` 并导出
  `VCPKG_INSTALLATION_ROOT`，**不再设置 `VCPKG_ROOT`**；
  workflow 在 Windows job 级 `env` 显式指明 `VCPKG_ROOT:
  C:\vcpkg`（与缓存路径 `C:\vcpkg\installed` 一致）。
- Qt 6.10 起 Linux 桌面架构名是 `linux_gcc_64`，但 aqtinstall
  仍解压到 `<outputdir>/<version>/gcc_64`（见其 `metadata.py`
  的 `get_arch_dir_name`）；因此 `aqt install-qt` 传
  `linux_gcc_64`，而 `CMAKE_PREFIX_PATH` / `PATH` /
  `QT_PLUGIN_PATH` 继续用 `gcc_64`。aqt 版本过低会报
  `packages ['qt_base'] were not found`。Windows 架构
  `win64_msvc2022_64` 不变。

action 版本：`actions/checkout@v6`、`actions/cache@v5`
（当前各主版本均运行于 node24；v4 系是 node20，会被强制升级
运行并产生弃用警告）。

两个作业的 `QT_ROOT` 都在 checkout 后的 `Resolve Qt root`
步骤里由 `RUNNER_TEMP` 计算并经 `GITHUB_ENV` 导出：`runner`
上下文在 job 级 `env` 不可用，写在那里会导致整个 workflow
被 GitHub 拒绝（`Unrecognized named-value: 'runner'`），
表现为 Actions 页只有一条 "Invalid workflow file"、不产生
任何 check。缓存路径与 `QT_PLUGIN_PATH` 仍直接使用 step 级
`${{ runner.temp }}`（与 `QT_ROOT` 指向同一目录；`GITHUB_ENV`
的写入对 step 级 `env:` 的表达式不可见）。

`.github/workflows/lint.yml`（必过）：`ubuntu-latest` 上运行
`raven-actions/actionlint`（actionlint 固定 1.7.12，启用
shellcheck、关闭 pyflakes）。独立成文件是因为无效的
`ci.yml` 会被整份拒绝，写在其内部的 lint 作业同样不会运行。
本地推送前可装 `actionlint`（`winget install --id
rhysd.actionlint -e`，新开终端生效）后在仓库根目录直接执行
`actionlint`；Windows 本地无 shellcheck 时会跳过 bash 片段
检查。

CI 运行记录：首次运行（提交 `072636f`）lint 因 Linux aqt 步骤
的 `$QT_VERSION`/`$QT_ROOT` 未加引号（shellcheck SC2086）失败，
Windows 因 `$env:VCPKG_ROOT` 为空失败，Linux 因架构名
`gcc_64` 失败；均已在上文对应处修复。后续仍需观察 Linux
预编译 Qt（上游按 RHEL 9.4 构建）在 `ubuntu-latest` 的运行时
动态库依赖，以及 Windows 首次构建 ICU 的耗时（vcpkg 缓存
生效后会缩短）。本地以同一组命令（Release + tests + ctest）
复现；推送后请继续在本节记录结果。

## vendored 代码规则

`third_party/qmarkdowntextedit` 只允许保留
`PATCHES.md` 记录的最小钩子（高亮器虚函数与创建工厂）。
任何新的本地改动必须同时更新 `PATCHES.md`；升级 vendored
版本时按其中步骤重放。应用侧行为放在
`src/ui/guidance_highlighter.*`，不要再写回 vendored 目录：
CJK 间距经 `applyMonoSpacing` 钩子，代码格式的字号/等宽
经 `GuidanceMarkdownHighlighter::refreshTextFormats()`
在 vendored `initTextFormats()` 之后回填格式表。

## 旧本地分支审计（第三阶段 3.11）

审计基点 `test/alpha`（`37a6618`）。方法：`git branch
--merged/--no-merged`、`git rev-list` 祖先关系、
`git log --cherry-pick --right-only` patch 等价检查，及逐
提交主题与 `test/alpha` 后续重写提交的对照。

| 分支 | tip | merge-base | 独有提交 | cherry-pick 后仍独有 | 结论 |
| --- | --- | --- | --- | --- | --- |
| feat/cjk-monospace | b28e191 | df38c5b | 3 | 0 | 已覆盖，删除 |
| feat/upstream-medium-picks | 9516c02 | 6f55c9c | 3 | 0 | 已覆盖，删除 |
| fix/SEC-fixes | 3f99021 | 4da0176 | 4 | 0 | 已覆盖，删除 |
| fix/alpha-followups | 57949c6 | 57949c6 | 0 | 0 | 已合并（祖先），删除 |
| fix/phase2-followups | c1c8cc4 | 57949c6 | 9 | 0 | 已覆盖，删除 |
| fix/security-clean | 7b57565 | 4da0176 | 12 | 8 | 见下，存档后删除分支 |
| fix/upstream-small-picks | f23a68a | 8443b31 | 9 | 0 | 已覆盖，删除 |

`fix/security-clean` 的 12 个提交中 4 个与 `test/alpha` patch
等价；其余 8 个是同一批安全修复的早期版本，已被
`test/alpha` 的后续提交以重写形式覆盖（对照：`b3ee958`
元数据校验与图片解码上限、`de90203` 下载/外部 URL/文档路径
限制、`81d9b83` 备份恢复与构建/设置加固、`50250fe` 粘贴远程
图片拦截、`02b501c` JSON 权限与词条覆盖防护，以及持续增长
的回归测试）。为保险，删除分支前已为其 tip 建立本地存档
tag `archive/2026-fix-security-clean`（指向 `7b57565`，未
推送）；确认无遗留工作后可删除该 tag。

保留：`test/alpha`、`main`、`origin/main`、
`origin/test/alpha`、`upstream/main`；远程分支不删除。
工作分支 `refactor/phase3-modular` 已合入 `test/alpha`
并删除。

## 第三阶段验收记录

- 全新构建目录（Release、`GUIDANCE_BUILD_TESTS=ON`，Ninja +
  MSVC 2022 + Qt 6.10.3）构建成功；`ctest --output-on-failure`
  全绿。`guidance_tests` 需要 Qt 与 ICU 的 `bin` 在 `PATH`
  （或经部署的目录）中——CI 与本地验证均已按此设置；缺失时
  进程以 `0xC0000135`（DLL 未找到）退出。
- 测试覆盖：拆分前后 `-functions` 集合一致（101 个槽位）；
  本地结果 94 通过、7 跳过（环境性，含 Windows 符号链接与
  Unix 权限用例），无新失败。`test_main` 断言
  `:/icons`/`:/media` 资源已链入两个可执行文件。
- 手工检查项的自动化对应：代码块 CJK 间距/缩放/撤销与
  源码-排版切换（`test_mono_undo`）、表格过宽自适应与拖动列
  边界（`test_search_tables`）、图片插入/粘贴/导出与素材清理
  （`test_editor`/`test_assets_export`/`test_core`）、词条
  保存/备份/损坏恢复/重建/未跟踪保护
  （`test_storage_recovery`）、源码模式查找替换与状态栏
  （`test_search_tables`）。本轮未做真实 GUI 人工冒烟（无头
  环境且避免触碰用户真实数据目录），建议合并前在本机按
  README 快速过一遍上述清单。
- CI：`.github/workflows/ci.yml` 已提交；Windows 作业为
  必过门槛，Linux 作业为 best-effort，尚待首次在 GitHub
  Actions 上实际运行后记录结果（按当前要求不推送）。
- 后续修正：`fix/security-clean` 存档 tag
  `archive/2026-fix-security-clean` 已重建并验证可达；
  `main.cpp` 已移入 `src/app/`（与文档目录树一致）；vendored
  代码格式字号/等宽的 9 处设置已移出至
  `GuidanceMarkdownHighlighter`，vendored 仅剩钩子（见
  `PATCHES.md` 第 4 条）；测试 `alpha` 未用变量警告已清理，
  其余警告基线见下节。

## 构建警告基线

全新 Release 构建（MSVC `/W4`）当前输出 9 条警告、0 错误，
均为既有存量（第三阶段拆分前的头文件实现与 vendored 上游
代码中同名存在，逻辑未改），非重构引入；`tests/` 的
`C4189 'alpha'` 未用变量已清理。基线清单：

- `src/ui/editor.cpp:328` C4458 `scale` 隐藏成员；
- `src/ui/office.cpp:344` C4458 `data` 隐藏成员，
  `:1254/:1261` C4189 `mergeCells`/`splitCells` 未使用局部
  变量（表格合并/拆分 QAction 就地创建，指针未保存）；
- `src/ui/writing_page.cpp:1013/:1018` C4458 `data` 隐藏成员；
- `third_party/qmarkdowntextedit/markdownhighlighter.cpp:2263`
  C4456 `i` 隐藏先前局部声明；
- `third_party/qmarkdowntextedit/qmarkdowntextedit.cpp:1194/:1201`
  C4456 `pos` 隐藏先前局部声明。

新增代码不得增加该清单；清理存量警告时同步更新本节。CI
与本地一致，不使用 `/WX`。

## 仓库卫生

- `.gitignore` 覆盖 `build/`、`.vs/`、`CMakeUserPresets.json`、
  `diary.corrupt-*.json`、`*.before-*.json`、本地数据目录与
  MSVC 构建产物；`.gitattributes` 标记二进制资源。
- 已确认无构建产物、备份或临时文件被跟踪
  （`git ls-files` 检查）。用户数据（如 `~/.Guidance`）不进仓库。
