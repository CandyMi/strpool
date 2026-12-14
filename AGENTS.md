# AGENTS.md

本文件面向在本仓库工作的 AI 编码代理与新贡献者。开始修改前先读本文件；
分支与提交规范见 [CONTRIBUTING.md](CONTRIBUTING.md)，公开 API 与构建方式见
[README.md](README.md)，源码结构、内部设计与性能数据见
[DESIGN.md](DESIGN.md)。

## 项目概览

strpool 是一个线程安全字符串驻留池，由 `src/strpool.c` 集成三个独立的
单头文件组件（`strhash.h`、`rwlock.h`、`cchashmap.h`），采用 BSD-3-Clause
许可。

| 路径 | 作用 |
| --- | --- |
| `src/strpool.h` | 公开 C ABI（不透明句柄 + 分配器钩子） |
| `src/strpool.c` | 分片、锁、arena、哈希表适配与 intern/lookup 实现，C11 |
| `src/strhash.h` | 64/32 位非加密字符串哈希，header-only |
| `src/cchashmap.h` | 侵入式链式哈希表，header-only |
| `src/rwlock.h` | 跨平台读写锁，header-only |

三个头文件彼此独立，`src/strpool.c` 是它们唯一的集成点，也是唯一的 `.c`
实现文件。

## 硬性约束

1. **零依赖、单头文件。** 组件实现留在各自 `.h` 中，`strpool` 实现放在
   `src/strpool.c`。只允许 C 标准库和已支持的平台 API，不新增第三方依赖或
   构建期代码生成。
2. **保持公共 API/ABI 稳定。** `strpool.h` 的函数签名、类型名和
   `STRPOOL_API` 导出不可随意修改；新增能力优先新增函数；`strpool_t` 保持
   不透明。`allocator.realloc` 是公开 ABI 的一部分，不要在 minor 版本删除。
3. **C/C++ 双语言、头文件可独立包含。** 头文件必须能被 C++ 直接包含；
   需要跨翻译单元链接的声明放在 `extern "C"` 内。include guard 固定为
   `<FILE>_H`，内部宏在文件末尾 `#undef`。不要使用 `new`、`class` 等会
   破坏 C++ 包含的标识符。
4. **不改变哈希语义。** `strhash.h` 的常量与吸收流程一旦变更就会改变所有
   摘要，除非维护者明确要求并接受破坏性变更，否则不要动。该哈希不是
   密码学哈希，不得用于 MAC、签名、密码存储或对抗性完整性校验。
5. **平台分支必须同时成立。** 修改 `_WIN32` / `_MSC_VER` / GCC/Clang 分支
   时，保证其他分支仍可编译；不要删除 `STRHASH_NO_INT128` 等兼容开关。
   POSIX `rwlock_t` 的 `state` + `writer` 两个原子字缺一不可：删除
   `writer` gate 会让多个 writer 同时进入。
6. **Windows 静态/动态链接。** 动态库由 `src/strpool.c` 内部定义
   `STRPOOL_BUILD` 导出；静态库必须定义 `STRPOOL_STATIC`，不得使用
   `dllimport`/`dllexport`。CMake 静态目标会自动传播该宏。
7. **内存与并发契约写进文档。** 谁分配、谁释放、指针何时失效、函数能否
   并发调用，必须写明。所有内部分配（包括 cchashmap 的桶数组）必须经过
   `strpool_allocator_t`；分配失败返回 `NULL`，不要 `abort`。
   `strpool_destroy()` 不得与其他调用并发。关闭分片 padding 或改变布局前
   必须用 `strpool_bench_padding` 取得对比数据。
8. **测试/基准钩子不进入发布 ABI。** `STRPOOL_TEST` 仅由测试构建定义，
   暴露 `strpool_test_*`；`RWLOCK_STATS` 仅用于 POSIX benchmark，使用线程
   局部计数且不改变 `rwlock_t`。生产构建不得定义这两个宏。

## 代码风格

- **缩进**：以所在文件为准。`src/cchashmap.h` 使用 2 个空格，其余源文件与
  `tests/` 使用 4 个空格；预处理指令按现有层级缩进；禁止制表符。
- **排版**：代码与注释尽量控制在 80 列内；K&R 大括号；单行
  `if (...) return;` 可保留。
- **注释**：使用 `/* ... */`，不用 `//`。公开 API 使用 Doxygen，并在行为、
  所有权、线程安全或失败路径变化时同步更新。
- **命名**：公开函数为 `模块_动作`，类型以 `_t` 结尾，宏全大写并带模块
  前缀；内部辅助函数沿用现有前缀（`strpool_*`、`strhash_priv_*`、
  `_cchashmap_*`）。
- **测试**：`tests/` 使用统一的 `CHECK` 宏；新增行为覆盖成功与失败路径；
  跨平台用例不要依赖 pthread。
- **其他**：除 `src/cchashmap.h` 已有的框线字符外保持 ASCII；不做与改动
  无关的格式化、重命名或重排；不要为消除警告而删除功能或放宽类型。

## 构建与验证

底线是 CMake + CTest；完整选项与宏见 [README.md](README.md)。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTRPOOL_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --build build --target strpool_cpp_compile
```

Sanitizer 与 fuzz：

```sh
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DSTRPOOL_BUILD_TESTS=ON -DSTRPOOL_SANITIZERS=address,undefined
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure

cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug \
  -DSTRPOOL_BUILD_TESTS=ON -DSTRPOOL_SANITIZERS=thread
cmake --build build-tsan --parallel
ctest --test-dir build-tsan --output-on-failure

cmake -S . -B build-fuzz -DSTRPOOL_BUILD_TESTS=ON \
  -DSTRPOOL_BUILD_FUZZ=ON -DSTRPOOL_FUZZ_RUNS=100000
cmake --build build-fuzz --target strpool_fuzz_run
```

独立包含检查：

```sh
for h in src/strpool.h src/strhash.h src/cchashmap.h src/rwlock.h; do
  cc -std=c11 -Wall -Wextra -Wpedantic -Wno-unused-function \
     -fsyntax-only -x c "$h" || exit 1
  c++ -std=c++17 -Wall -Wextra -Wpedantic -Wno-unused-function \
      -fsyntax-only -x c++ "$h" || exit 1
done
```

按改动选择额外验证：

- 内存或并发：ASan/UBSan 或 TSan 配置并运行 CTest。
- `rwlock.h` 内存序：`cc -O2 -S`（x86_64）和
  `clang --target=aarch64-linux-gnu -O2 -S`（ARM64）检查
  `lock`/`ldar`/`stlr` 等屏障指令；`strpool_bench_rwlock_run` 提供竞争数据。
- 分片布局或 padding：`strpool_bench_padding` 做 padded/unpadded 对比。
- 热路径：`strpool_bench_matrix`。
- `strhash.h`：`strpool.hash_fallback` 比较默认摘要与
  `-DSTRHASH_NO_INT128`。
- 需要单独复现时，在仓库外写临时程序并链接 `src/strpool.c`。

CI 覆盖 Linux（GCC、Clang）、macOS（Clang）和 Windows（MSVC 静态/共享）。
Windows 只跑可移植的 smoke、cchashmap 与 C++ 测试；POSIX 跑完整线程、
benchmark 与 fuzz，并额外检查独立头文件、install + pkg-config、ASan/UBSan、
TSan、unpadded、32 分片和 libFuzzer。

## 修改工作流

1. 先读目标文件顶部注释与相关 Doxygen 说明，确认既有契约。
2. 只改必要文件；同步更新受影响的文档注释，公共 API/构建变化更新
   README.md，设计或性能变化更新 DESIGN.md。
3. 按上面的矩阵运行验证，并在最终答复中说明改了什么、如何验证、是否影响
   ABI。
4. 按 `CONTRIBUTING.md` 的 Conventional Commits 规范提交；不提交构建
   产物、编辑器配置或临时脚本。
