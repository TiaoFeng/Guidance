# AGENTS.md

## 项目与架构
- Guidance：离线 C++17 / Qt 6 词典与日记编辑器，强调轻量、高效、安全、精简；支持 Windows 与 Linux。
- 分层单向依赖：`app → ui → storage ↔ core`。`src/core` 不得依赖 UI，`monometrics.h` 保持纯度量、不依赖 QtWidgets。
- 主程序入口：`src/app/main.cpp`；主窗口在 `src/app/diary_window.*`。
- 分层目标：`guidance_core` / `guidance_storage` / `guidance_ui` / `guidance_app` 分别对应 `core`/`storage`/`ui`/`app` 层；Qt 资源经 `guidance_res` OBJECT 库链接。新增源文件须修改根 `CMakeLists.txt` 的对应层目标。
- 更详细的模块、分支与 CI 说明见 `docs/development.md` 和 `docs/upstream.md`。

## 构建与测试
- 依赖：Qt 6.10.3（Widgets、Svg、PrintSupport、GuiPrivate、Qml）、CMake ≥ 3.22；Windows 本地验证环境为 MSVC 2022（预设默认 Visual Studio 多配置，Ninja 需 Developer PowerShell 提供 `cl.exe` 环境）。
- 标准流程（预设）：复制 `CMakeUserPresets.json.example` 为 `CMakeUserPresets.json` 填入本机路径，再 `cmake --preset local-dev` / `cmake --build --preset local-dev` / `ctest --preset local-dev`，或 `just build` / `just test` / `just run`。仓库预设 `dev`/`debug`/`package` 读 `QT_ROOT`。
- 不使用预设的标准流程：
  ```bash
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DGUIDANCE_BUILD_TESTS=ON \
        -DCMAKE_PREFIX_PATH="<Qt prefix>"
  cmake --build build
  ctest --test-dir build --output-on-failure
  ```
- 运行 `guidance_tests` 需要 Qt 的 `bin` 在 `PATH`；无头环境设置 `QT_QPA_PLATFORM=offscreen`。通过 `ctest` 运行时，Windows 上这些变量及 `QT_PLUGIN_PATH`、`QT_QPA_FONTDIR`、`QT_FORCE_STDERR_LOGGING` 由 CMake 从导入目标推导（CMake ≥ 3.22），无需手动设置。
- Visual Studio 等多配置生成器使用 `cmake --build build --config Release` 与 `ctest --test-dir build -C Release --output-on-failure`。
- `./build/guidance_tests -functions` 列出全部测试槽；`-o file,txt` 为每个套件写独立日志。
- 测试基线：235 个槽中 224 通过、11 个环境性跳过（详见 `docs/development.md`）；MSVC `/W4` 基线为 7 条既有警告。新增代码不得引入新警告。
- CI（`.github/workflows/ci.yml`、`build.yml`、`release.yml`、`lint.yml`）要求 Windows 与 Linux 作业通过，并用 actionlint 检查 workflow；推送 `v*` 标签会打包并发布 GitHub Release；workflow 环境细节见 `docs/development.md`。

## 代码与安全约束
- 安全边界不可降级：图片仅限本地/已有素材，不联网下载；路径约束、图片解码上限、导出校验、粘贴 `data:` 图片策略、索引备份与损坏恢复均是对外承诺。改动图片、路径、URL、备份逻辑时须补 `tests/` 回归测试。外部挂载文档只能原地读写用户显式选择的外部文件；预览相对图片限制在该文档所在目录的规范子树内；删除、解除挂载与清理不得删除外部文件。
- `third_party/qmarkdowntextedit` 只保留 `PATCHES.md` 记录的最小钩子；任何 vendored 改动必须同步更新 `PATCHES.md`。应用侧高亮/等宽行为放在 `src/ui/guidance_highlighter.*`，不要写回 vendored 目录。
- 许可合规：保留上游 serial2007/Guidance 的 MIT 版权与许可声明（`NOTICE`、`THIRD-PARTY-NOTICES.md`）；新增或升级第三方组件/图标时同步更新 `README.md`、`NOTICE`（如涉及归属）、`THIRD-PARTY-NOTICES.md` 与 `packaging/license-files.txt`。
- 不自动合并 `upstream/main`，也不把 `test/alpha` 合入 `main`；上游功能按 `docs/upstream.md` 单个移植并适配本地分层。
- `src/core/undohistory.cpp` 使用 Qt 私有头，相关隔离必须保留；升级 Qt 后需重新验证。
- 新功能保持与周边一致的命名、分层与代码风格；重构单元保持行为不变。

## Git、分支与隐私
- `main` 是上游镜像，禁止在 `main` 上开发或向 `main` 合入。
- 只在用户指定的分支上工作；未指定时先询问。不要在未获指示时提交、合并或推送。
- 禁止 push，禁止向 `upstream` 提交或发起合并/PR。
- 允许在用户要求或合适时提交 commit：格式为 `type(scope): summary`（类型英文小写），粒度合理、不要拆成大量碎片提交；每个提交应可编译、测试通过。
- 保护隐私：除 git 提交记录的笔名与邮箱外，不要向仓库或提交写入任何个人信息、本机路径、配置、凭据或用户数据；提交前检查 `git status` / `git diff`。
- 保持仓库卫生：不要提交 `build/`、`.Guidance/`、`*.before-*.json`、`diary.corrupt-*.json`、IDE/构建产物；新增忽略项同步维护 `.gitignore`。
