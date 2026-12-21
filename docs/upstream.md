# 与上游的分叉（upstream/main）

远程关系：`origin` 是本仓库的分叉（TiaoFeng/Guidance），
`upstream` 指向 serial2007/Guidance。本地开发线为
`test/alpha`，beta/发布线为 `test/beta`；`main` 仅作 `origin/main`
的本地镜像。

## 当前分叉状态

- 共同祖先为 `4da0176`（Initial commit），双方此后无共同提交。
- 许可：上游于提交 `120ef3c`（2026-12-19，`License Guidance under MIT and
  document upstream component and icon licenses`）添加 MIT `LICENSE`，
  版权行为 `Copyright (c) 2026 Guidance contributors`，并在 README 写明
  Guidance 原创代码与文档采用 MIT。本仓库所基于的 `4da01768bf` 属于该仓库
  历史，上游 MIT 版权与许可声明保留在根目录 `NOTICE` 与
  `THIRD-PARTY-NOTICES.md`（发布包同步携带）；本地新增代码与文档按
  BSD-3-Clause 发布（见 `LICENSE`）。后续移植上游提交时须保留 MIT 归属并
  同步更新上述声明文件。
- 结构：本地源码整理为 `src/{app,core,storage,ui}`
  与 `guidance_core` 库分层；上游仍以根目录头文件/源文件组织，
  并保留自己的 `mdstore`/`entryarchive`/`imagefiles` 存储实现。
- 两边差异面较大且各自独立演进，直接合并的冲突成本很高。

## 主要差异面

上游独有（本地未移植）：

- 公式与渲染：`formula.h`（完整公式编辑、着色与排版；本地仅移植了
  内部公式预览所需的最小 MathJax TeX→SVG 渲染子集，见
  `src/ui/formula_renderer.*` 与 `third_party/mathjax/`）。
- 语法检查：`grammarcheck.h`。
- 源码模式增强：`codesyntax.*`、`codescroll.*`、`rawcode.h`、
  `sourceformat.*`、`monopaint.h`（上游的等宽实现与本地
  `monometrics.h` + `WritingPage` 路线不同）。
- 存储实现：`mdstore.*`、`entryarchive.*`、`imagefiles.*`、
  `recent.h`（最近文件页），以及 `cmake/DeployWindows.cmake`
  部署脚本（本地使用 `windeployqt` POST_BUILD）。

本地独有（上游没有对应实现）：

- 安全边界：素材路径约束、图片解码上限、导出校验、粘贴
  `data:` 图片策略、索引备份与损坏恢复、词条文件防护，
  以及 `tests/` 下的回归测试套件。
- 存储：`DiaryStore`（`src/storage/diary_store.*`）与
  `assetrefs` 引用管理；上游对应实现为 `mdstore`/`entryarchive`。
- 模块分层与 `guidance_core` 共享库、vendor 高亮器钩子
  （见 `third_party/qmarkdowntextedit/PATCHES.md`）。
- 视图交互与派生状态：列表标记字体/缩进、图片段落行高、图片移动与
  缩放、文档缩放，以及表格/图片显示适配和打印/PDF 分页适配
  （见 `docs/development.md` 的“派生视图状态与存储边界”）。
- 外部 Markdown 挂载：活页本式一级词条、外部 `.md` 原地源码编辑与手动
  保存、只读富文本预览（相对图片与 MathJax 公式）、多选移动/删除语义
  以及索引格式 3（见 `docs/development.md` 的“外部 Markdown 挂载与预览边界”）。

两边都改过的核心文件（`editor.h`、`formatting.h`、`office.h`、
`main.cpp`、`markdown.h`、`document.h`、`monometrics.h`、
`tree.h`）自共同祖先后各自演进，直接合并的冲突成本很高。

## 合并策略

**不自动合并 `upstream/main`，也不把 `test/alpha` 合入
`main`。** 上游功能按单个功能单独评估移植：

1. 从 `upstream/main` 的单个提交或单个功能文件出发，列出它
   依赖的上游内部结构（如 `mdstore`、`monopaint`）。
2. 判断与本地对应模块（`core`/`storage`/`ui`）的接口差异；
   移植时按本地分层重新实现或适配，不整文件覆盖。
3. 安全边界不得降级：新代码必须通过 `guidance_tests` 既有
   用例；涉及图片/路径/URL/备份的移植需补对应回归测试。
4. vendored 目录不跟随上游 Guidance 的 C++ 代码移植；仅当
   上游更新了 qmarkdowntextedit 本体时，才按
   `PATCHES.md` 的流程升级并重放钩子。
5. 移植完成后在 `test/alpha` 的工作分支上验证（Release 构建
   + `ctest`），合回 `test/alpha`；不写回 `main`。

记录方式：每次移植在对应提交说明中注明来源提交与本地落位
模块，必要时在本文件补充一行差异变化。

## 修复吸收跟踪

上游提交的适用性审计、移植状态与探针本地化映射见
[`docs/upstream-fixes.md`](upstream-fixes.md)。维护规则：

- 只吸收适用于本地已有功能的修复；新增功能按需挑选，不整体照收。
- 阶段工作按模块从 `test/alpha` 拉出工作分支，验证通过后合回
  `test/alpha` 并删除分支。
- 第一阶段已完成：段落间距与空段落 Return、混合选区字符样式、表格折叠网格、
  大纲跳转置顶与表格单元格空段落保持（提交 `e4dcca8`、`866ff2e`、`f86d00d`、
  `7a15f54`、`87f87ed`）。
- 第二阶段已完成：光标闪烁持久化、Ctrl+链接按下/释放配对与格式刷选区校验、
  源码/正文切换保留撤销历史、字体刷新保留撤销、行内代码整体退出、跨缩放粘贴字号、
  标题字号随默认字体重算，并本地化 history/inline-exit/clipboard/default-css 探针
  与空首段富文本往返回归（提交 `41dfcef`、`00a16d2`、`5c81aba`、`c77da85`、
  `9c03a85`、`e261e19`、`8c6381f`、`0121b68`、`f6a5b27`）。
- 第三阶段审计与修复已完成：Markdown 图片尺寸共享上限校验、字体对话框未改字号不写入显式字号、
  拖动取消 Ctrl+链接激活、行基线稳定本地化测试；跟踪表剩余条目已完成适用性分诊，
  部分移植项未吸收的内容见跟踪表（提交 `e7aaa04`、`98cc053`、`e392ef1`、`0bcae8d`）。
