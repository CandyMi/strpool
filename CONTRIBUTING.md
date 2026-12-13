# 贡献指南

strpool 是一组可独立使用的单头文件 C 库。本文件约定分支模型、提交信息与 PR 流程；代码风格与实现约束见 [AGENTS.md](AGENTS.md)。

## 基本原则

- 一个提交只做一件事，可独立编译、独立回滚。
- 不提交构建产物、编辑器配置或临时文件（见 `.gitignore`）。
- 不重写已推送的公共分支历史。
- 破坏兼容性的改动必须显式标注，并说明迁移方式。

## 分支模型

`master` 始终保持可发布。功能与修复通过短生命周期分支 + Pull Request 合入。

| 分支前缀 | 用途 | 示例 |
| --- | --- | --- |
| `feat/` | 新功能 | `feat/strpool-lookup` |
| `fix/` | 缺陷修复 | `fix/rwlock-writer-starvation` |
| `perf/` | 性能优化 | `perf/cchashmap-resize` |
| `refactor/` | 不改变外部行为的重构 | `refactor/strhash-absorb` |
| `docs/` | 文档 | `docs/contributing` |
| `test/` | 测试 | `test/strpool-intern` |
| `build/`、`ci/`、`chore/` | 构建、CI、杂务 | `chore/gitignore` |
| `revert/` | 回滚 | `revert/strpool-lookup` |

分支名使用小写 kebab-case，描述控制在 3–5 个单词。开始工作前从最新 `master` 切出；PR 前用 `git rebase master` 整理提交，不要把 `master` merge 进功能分支。

## 提交信息规范

采用 [Conventional Commits 1.0.0](https://www.conventionalcommits.org/)，提交信息使用英文：

```
<type>(<scope>): <subject>

<body>

<footer>
```

### type

| type | 含义 | 版本影响 |
| --- | --- | --- |
| `feat` | 新增功能 | MINOR |
| `fix` | 修复缺陷 | PATCH |
| `perf` | 性能优化 | PATCH |
| `refactor` | 重构，不改变外部行为 | — |
| `docs` | 仅文档 | — |
| `style` | 格式或空白调整，不改变逻辑 | — |
| `test` | 测试 | — |
| `build` | 构建系统或依赖 | — |
| `ci` | CI 配置 | — |
| `chore` | 其他杂务 | — |
| `revert` | 回滚已有提交 | — |

### scope

按受影响的文件选择；一次改动横跨多个模块时可省略。

`strpool`、`strhash`、`cchashmap`、`rwlock`、`tests`、`build`、`ci`、`docs`、`repo`

### 写作要求

- 使用英文祈使句，`: ` 后小写开头，句末不加句号。
- 标题不超过 72 个字符，聚焦“做了什么”。
- 正文说明“为什么”和关键取舍，每行不超过 72 个字符；简单改动可省略。
- 一个提交只包含一类逻辑变更；禁止把格式化与功能修复混在一起。
- 关联 issue 放在 footer：`Closes #12`、`Refs #34`。
- 破坏性变更在 type/scope 后加 `!`，并在 footer 用 `BREAKING CHANGE:` 说明影响与迁移方式。

### 示例

```
feat(strpool): add non-inserting lookup

strpool_lookup() lets callers probe the pool without allocating or
growing it, which is required for untrusted input paths.

Closes #12
```

```
fix(rwlock): prevent writer starvation under sustained readers

BREAKING CHANGE: rwlock_wrlock() no longer spins indefinitely while
new readers keep arriving; it now blocks new readers until the writer
has acquired the lock.
```

```
docs(repo): document commit and branch conventions
```

## 提交前检查

- [ ] CMake 配置、构建与 CTest 通过（推荐，跨平台）：
  ```sh
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTRPOOL_BUILD_TESTS=ON
  cmake --build build --parallel
  ctest --test-dir build --output-on-failure
  ```
- [ ] C++ 实现编译目标通过：`cmake --build build --target strpool_cpp_compile`。
- [ ] 并发或内存管理改动使用 `-DSTRPOOL_SANITIZERS=address,undefined` / `thread` 配置并运行 CTest。
- [ ] 输入解析、边界或失败路径改动配置 `-DSTRPOOL_BUILD_FUZZ=ON` 并构建 `strpool_fuzz_run`。
- [ ] 热路径或锁实现改动构建 `strpool_bench_matrix` / `strpool_bench_rwlock_run`，并在 PR 中记录前后数据。
- [ ] 分片布局或 padding 改动构建 `strpool_bench_padding`，并在 PR 中记录 padded/unpadded 数据。
- [ ] Windows 相关改动说明是否通过 MSVC 静态/共享 CI（Windows 只运行可移植测试）。
- [ ] 安装后可用 `pkg-config --cflags --libs strpool` 找到库与头文件。
- [ ] 公共 API 的行为、内存所有权与线程安全假设已写入 Doxygen 注释。
- [ ] 没有提交构建产物、编辑器文件或临时脚本。
- [ ] 提交信息符合上述格式，提交历史可逐个独立回滚。

## Pull Request

1. PR 标题使用与提交信息相同的 `<type>(<scope>): <subject>` 格式。
2. 描述包含：变更内容、动机、对公共 API/ABI 的影响、验证方式。
3. 涉及平台相关代码（`_WIN32`、MSVC、GCC/Clang 内建）时，说明已验证的平台与编译器。
4. 保持提交原子化，使用 **Rebase and merge** 合入；合入后删除分支。
5. 至少一名维护者 review。review 期间追加的修正使用 `fixup!` 提交，合入前 squash 到对应原子提交，不要压平彼此独立的变更。

## 版本与发布

- 版本号遵循 [Semantic Versioning](https://semver.org/)：`MAJOR.MINOR.PATCH`。
- 发布使用带注释的标签：`git tag -a v1.2.3 -m "v1.2.3"`，并推送标签。
- 发布说明从 Conventional Commits 生成，破坏性变更与安全相关修复必须置顶。
