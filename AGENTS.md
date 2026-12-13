# AGENTS.md

本文件面向在本仓库工作的 AI 编码代理与新贡献者。开始修改前先读本文件；Git 分支与提交规范见 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 项目概览

strpool 是一个线程安全字符串驻留池，实现复用仓库内 `src/` 下的三个单头文件组件（`strhash.h`、`rwlock.h`、`cchashmap.h`），采用 BSD-3-Clause 许可。

| 路径 | 作用 | 语言基线 | 当前状态 |
| --- | --- | --- | --- |
| `src/strpool.h` | 公开 C ABI（不透明句柄 + 分配器钩子） | 仅依赖 `<stddef.h>`，C/C++ 可用 | 公开接口 |
| `src/strpool.c` | 分片、锁、arena、哈希表适配与 intern/lookup 实现 | C11 | 已实现并测试 |
| `src/strhash.h` | 64/32 位非加密字符串哈希 | C99（`<stdint.h>`） | 完整 header-only 实现 |
| `src/cchashmap.h` | 侵入式链式哈希表，桶数组内联 | C99（`<stdbool.h>`）/ C++ | 完整；支持 per-map allocator |
| `src/rwlock.h` | 跨平台读写锁 | POSIX：C11 原子或 GCC/Clang `__sync_*`；Windows：SRWLOCK | 完整；POSIX 为两字布局 |

仓库级文件：`.gitignore`、`.gitattributes`（LF 归一化）、`CONTRIBUTING.md`、`LICENSE`、`README.md`、`CMakeLists.txt`、`cmake/`、`tests/`、`.github/workflows/ci.yml`。`src/strhash.h`、`src/rwlock.h`、`src/cchashmap.h` 彼此独立；`src/strpool.c` 是它们唯一的集成点。

## 硬性约束

1. **零依赖、单头文件组件。** `strhash.h`、`rwlock.h`、`cchashmap.h` 的实现留在各自 `.h` 中；`strpool` 的实现放在 `src/strpool.c`。只允许 C 标准库和已支持的平台 API，不要新增第三方依赖或构建期代码生成。
2. **保持公共 API/ABI 稳定。** `strpool.h` 的函数签名、类型名和 `STRPOOL_API` 导出不可随意修改；新增能力优先新增函数。`strpool_t` 保持不透明。`cchashmap_t` 的 per-map allocator 字段是必要扩展，但 `cchashmap_init()` 的默认行为必须保持不变。
3. **C 与 C++ 双语言可用。** 头文件必须能被 C++ 直接包含；需要跨翻译单元链接的声明放在 `extern "C"` 内（`strpool.h`、`strhash.h`、`cchashmap.h` 已如此，`rwlock.h` 是 `static inline`、不导出符号）。不要使用会破坏 C++ 包含的标识符（如 `new`、`class`）。
4. **头文件可独立包含。** include guard 固定为 `<FILE>_H`；内部宏在文件末尾 `#undef`，不得泄漏到调用方翻译单元。
5. **不改变哈希语义。** `strhash.h` 的常量与吸收流程一旦变更就会改变所有摘要；除非维护者明确要求并接受破坏性变更，否则不要动。该哈希**不是密码学哈希**，不得用于 MAC、签名、密码存储或对抗性完整性校验。
6. **平台分支必须同时成立。** 修改 `_WIN32` / `_MSC_VER` / GCC/Clang 分支时，保证其他分支仍可编译；不要删除 `STRHASH_NO_INT128` 等兼容开关。POSIX `rwlock_t` 的 `state` + `writer` 两个原子字缺一不可：`writer` gate 保证并发 `rwlock_wrlock()` 互斥，删除后会退化为多个 writer 同时进入。
7. **Windows 静态/动态链接。** 动态库由 `src/strpool.c` 内部定义 `STRPOOL_BUILD` 导出；静态库必须定义 `STRPOOL_STATIC`，不得使用 `dllimport`/`dllexport`。CMake 静态目标会自动传播该宏，手写构建需要自行定义。
8. **内存与并发契约写进文档。** 谁分配、谁释放、指针何时失效、函数能否并发调用，必须写明。`strpool` 的所有内部分配（包括 cchashmap 的桶数组）必须经过 `strpool_allocator_t`；分配失败返回 `NULL`，不要 `abort`。`strpool_destroy()` 不得与其他调用并发。
9. **测试/基准钩子不进入发布 ABI。** `STRPOOL_TEST` 仅由测试构建定义，暴露 `strpool_test_*`；`RWLOCK_STATS` 仅用于 POSIX benchmark，使用线程局部计数且不改变 `rwlock_t`。生产构建不得定义这两个宏。
10. **不提交产物。** 构建输出、测试二进制、编辑器配置、临时脚本都不要提交；临时验证文件放在仓库外或 `build*/`。

## 代码风格

- **缩进**：以所在文件为准。`src/strpool.c`、`src/strpool.h`、`src/strhash.h`、`src/rwlock.h` 与 `tests/` 使用 4 个空格，`src/cchashmap.h` 使用 2 个空格；预处理指令按现有层级缩进；禁止制表符。
- **行宽**：代码与注释尽量控制在 80 列内；长函数签名可换行对齐。
- **大括号**：K&R 风格，左括号不另起一行；现有文件中已有单行 `if (...) return;`，保持一致即可。
- **注释**：使用 `/* ... */`，不用 `//`。公开 API 使用 Doxygen（`@brief`、`@param[in]`、`@return`、`@retval`、`@note`、`@warning`、`@see`）。行为、所有权、线程安全或失败路径有变化时同步更新注释。
- **命名**：公开函数为 `模块_动作`（`strpool_intern`、`strhash_hash`、`cchashmap_set`、`rwlock_rdlock`）；类型以 `_t` 结尾；宏全大写并带模块前缀；内部辅助函数沿用现有前缀（`strpool_*`、`strhash_priv_*`、`_cchashmap_*`）。
- **测试**：`tests/` 使用统一的 `CHECK` 宏；失败时打印文件/行号并退出。新增行为要同时覆盖成功与失败路径；跨平台可运行的用例不要依赖 pthread。
- **字符集**：除 `src/cchashmap.h` 已有的框线字符外保持 ASCII；不要引入新的非 ASCII 装饰字符。
- **格式**：不做与本次改动无关的格式化、重命名或重排。

## 构建与验证

使用 CMake + CTest：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTRPOOL_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix install

cmake --build build --target strpool_cpp_compile
cmake --build build --target strpool_bench_matrix
cmake --build build --target strpool_bench_rwlock_run
cmake --build build --target strpool_bench_padding
```

Sanitizer 配置：

```sh
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DSTRPOOL_BUILD_TESTS=ON -DSTRPOOL_SANITIZERS=address,undefined
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure

cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug \
  -DSTRPOOL_BUILD_TESTS=ON -DSTRPOOL_SANITIZERS=thread
cmake --build build-tsan --parallel
ctest --test-dir build-tsan --output-on-failure
```

Fuzz：

```sh
cmake -S . -B build-fuzz -DSTRPOOL_BUILD_TESTS=ON \
  -DSTRPOOL_BUILD_FUZZ=ON -DSTRPOOL_FUZZ_RUNS=100000
cmake --build build-fuzz --target strpool_fuzz_run

cmake -S . -B build-libfuzzer -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++ -DSTRPOOL_BUILD_TESTS=ON \
  -DSTRPOOL_BUILD_LIBFUZZER=ON -DSTRPOOL_FUZZ_RUNS=20000
cmake --build build-libfuzzer --target strpool_fuzz_libfuzzer_run
```

CMake 选项：`STRPOOL_SHARD_COUNT`（默认 16）、`STRPOOL_SHARD_PADDING`（默认 ON）、`STRPOOL_CACHELINE_SIZE`（默认 64）、`STRPOOL_BUILD_TESTS`、`STRPOOL_BUILD_BENCHMARKS`、`STRPOOL_BUILD_FUZZ`、`STRPOOL_BUILD_LIBFUZZER`、`STRPOOL_FUZZ_RUNS`、`STRPOOL_FUZZ_MAX_LEN`、`STRPOOL_SANITIZERS`、`STRPOOL_WARNINGS_AS_ERRORS`、`STRPOOL_INSTALL`、`BUILD_SHARED_LIBS`、`STRPOOL_BENCH_KEYS`、`STRPOOL_BENCH_ITERS`、`STRPOOL_BENCH_RWLOCK_THREADS`、`STRPOOL_BENCH_RWLOCK_ITERS`、`STRPOOL_BENCH_PADDING_THREADS`。Windows 上 CMake 只构建可移植的 smoke、cchashmap 和 C++ 测试；完整线程/基准/fuzz 套件仅在 POSIX 构建。安装后可用 `PKG_CONFIG_PATH="$PWD/install/lib/pkgconfig" pkg-config --cflags --libs strpool` 验证 pkg-config 文件。

分片默认按 `STRPOOL_CACHELINE_SIZE` 对齐/填充；改变分片布局或关闭 `STRPOOL_SHARD_PADDING` 时必须构建 `strpool_bench_padding` 做 padded/unpadded 对比。

`STRPOOL_SHARD_COUNT` 是编译期宏，必须是 2 的幂：

```sh
cc -std=c11 -DSTRPOOL_SHARD_COUNT=32 -Isrc -c src/strpool.c
```

### 独立包含检查

```sh
for h in src/strpool.h src/strhash.h src/cchashmap.h src/rwlock.h; do
  cc -std=c11 -Wall -Wextra -Wpedantic -Wno-unused-function \
     -fsyntax-only -x c "$h" || exit 1
  c++ -std=c++17 -Wall -Wextra -Wpedantic -Wno-unused-function \
      -fsyntax-only -x c++ "$h" || exit 1
done
```

### 行为验证

改动 `src/strpool.c`、`src/cchashmap.h` 或 `src/rwlock.h` 后至少运行 CMake + CTest；涉及内存/并发时用 `-DSTRPOOL_SANITIZERS=address,undefined` 或 `thread` 配置并运行 CTest。涉及 `rwlock.h` 内存序时，用 `cc -O2 -S`（x86_64）和 `clang --target=aarch64-linux-gnu -O2 -S`（ARM64）检查 `lock`/`ldar`/`stlr` 等屏障指令；`strpool_bench_rwlock_run` 提供门竞争、读者回退和读者等待数据。需要单独复现时，在仓库外写临时程序并链接 `src/strpool.c`：

```sh
cc -std=c11 -Wall -Wextra -g -fsanitize=address,undefined \
   -Isrc "$TMPDIR/smoke.c" src/strpool.c -o "$TMPDIR/smoke" && "$TMPDIR/smoke"
```

### 跨平台与 CI

- `.github/workflows/ci.yml` 覆盖 Linux（GCC、Clang）、macOS（Clang）、Windows（MSVC 静态/共享）。
- Linux/macOS 额外运行独立头文件检查、`strhash` int128/fallback 对比、install + pkg-config + 已安装消费者编译运行。
- Linux 额外覆盖 unpadded 与 `STRPOOL_SHARD_COUNT=32` 两种 CMake 配置，以及 libFuzzer 短跑。
- Windows 运行 `test_smoke`、`test_cchashmap_alloc`、`test_cpp`；POSIX 运行完整线程测试、benchmark 和 fuzz。
- `src/rwlock.h` 的 POSIX 分支有两个后端：C11 原子（默认）和 GCC/Clang `__sync_*`（`-std=gnu99`）。CTest 会分别运行 `strpool.rwlock_c11` 与 `strpool.rwlock_sync`。
- CI 通过 `strpool_cpp_compile` 目标把 `src/strpool.c` 当作 C++17 编译。
- 涉及 `src/strhash.h` 时，`strpool.hash_fallback` CTest 会比较默认与 `-DSTRHASH_NO_INT128` 摘要。

## 修改工作流

1. 先读目标头文件顶部注释与相关函数的 Doxygen 说明，确认既有契约。
2. 只改必要文件；不要顺手重构其他头文件或测试。
3. 更新受影响的文档注释；公共 API 或构建方式变化同步更新 `README.md`。
4. 按 `CONTRIBUTING.md` 的 Conventional Commits 规范提交，scope 取 `strpool`、`strhash`、`cchashmap`、`rwlock`、`tests`、`build`、`docs` 或 `repo`。
5. 运行与改动匹配的验证：CMake + CTest 是底线；内存/并发改动使用 `STRPOOL_SANITIZERS` 构建并运行 CTest；输入边界改动构建 `strpool_fuzz_run`；热路径或分片布局改动构建 `strpool_bench_matrix`/`strpool_bench_padding`。
6. 在最终答复中说明改了什么、如何验证、是否影响 ABI。

## 不要做

- 不要新增 `.c` 文件来拆分 `strhash.h`、`cchashmap.h`、`rwlock.h` 的单头文件形态；`src/strpool.c` 是唯一实现文件。
- 不要把核心源码移回仓库根目录；公共头文件与实现保留在 `src/`。
- 不要重命名公开符号、修改 include guard 或移除 `extern "C"`。
- 不要在实现中直接调用 `malloc`/`free` 绕过 `strpool_allocator_t` 或 `CCHASHMAP_*` 分配路径。
- 不要移除 POSIX `rwlock_t` 的 writer gate，或把两个原子字合并回单字。
- 不要在没有 `strpool_bench_padding` 数据的情况下关闭分片 padding 或移除对齐分配。
- 不要把 `strhash` 改成密码学哈希，或声称它适合安全用途。
- 不要提交 `build/`、`build-asan/`、`build-tsan/`、`build-cmake/`、`install/`、`*.o`、`*.dSYM/`、编辑器目录或临时测试程序。
- 不要在生产构建定义 `STRPOOL_TEST` 或 `RWLOCK_STATS`；它们只用于测试/基准。
- 不要在 minor 版本删除 `strpool_allocator_t.realloc`；它是公开 ABI 的一部分，当前实现未调用但保留给未来增长路径。
- 不要为了让警告消失而删除功能或放宽类型（如把 `size_t` 改成 `int`）。
