# 与上游的分叉（upstream/main）

远程关系：`origin` 是本仓库的分叉（TiaoFeng/Guidance），
`upstream` 指向 serial2007/Guidance。本地开发线为
`test/alpha`，beta/发布线为 `test/beta`；`main` 仅作 `origin/main`
的本地镜像。

## 当前分叉状态

- 共同祖先为 `4da0176`（Initial commit），双方此后无共同提交。
- 结构：本地源码整理为 `src/{app,core,storage,ui}`
  与 `guidance_core` 库分层；上游仍以根目录头文件/源文件组织，
  并保留自己的 `mdstore`/`entryarchive`/`imagefiles` 存储实现。
- 两边差异面较大且各自独立演进，直接合并的冲突成本很高。

## 主要差异面

上游独有（本地未移植）：

- 公式与渲染：`formula.h`（公式/MathJax 相关）。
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
