# Zeta 测试用例

## 目录结构

```
tests/
├── lex/                    # 词法测试
│   ├── 01_integer_literals.zt
│   ├── 02_float_literals.zt
│   ├── 03_string_literals.zt
│   └── 04_bool_null.zt
├── expr/                   # 表达式测试
│   ├── 01_arithmetic.zt     # 算术运算
│   ├── 02_comparison.zt     # 比较运算
│   ├── 03_logical.zt        # 逻辑运算 & 短路
│   ├── 04_bitwise.zt        # 位运算
│   ├── 05_ternary.zt        # 三元条件
│   ├── 06_string_ops.zt     # 字符串操作
│   ├── 07_is_operator.zt    # is 运算符
│   └── 08_precedence.zt     # 运算符优先级
├── stmt/                   # 语句测试
│   ├── 01_var_let.zt
│   ├── 02_assignment.zt     # 复合赋值
│   ├── 03_if_else.zt
│   ├── 04_while.zt
│   ├── 05_for_in.zt
│   ├── 06_break_continue.zt
│   ├── 07_return.zt
│   └── 08_block_scope.zt
├── func/                   # 函数测试
│   ├── 01_basic.zt
│   ├── 02_lambda.zt        # 函数字面量 & 高阶函数
│   ├── 03_recursion.zt
│   ├── 04_higher_order.zt  # map/filter/reduce
│   └── 05_function_value.zt # 具名函数作为一等值
├── class/                  # 类测试
│   ├── 01_basic.zt
│   ├── 02_constructor.zt
│   ├── 03_inheritance.zt
│   ├── 04_equals.zt        # _equals 自定义比较
│   ├── 05_iter.zt          # 自定义迭代器
│   ├── 06_super.zt         # super.method() 调用 (2 层继承)
│   └── 07_class_value.zt   # 类作为一等值
├── builtin/                # 内置函数 & 方法测试
│   ├── 01_print.zt         # 打印输出 (与 01_print.expected 比对)
│   ├── 01_print.expected   # 01_print.zt 的期望输出
│   ├── 02_array.zt
│   ├── 03_map.zt           # 任意类型键 / 计算键 / 对象身份键
│   ├── 04_iter_next.zt
│   ├── 05_error_check.zt
│   ├── 07_input.zt         # 标准输入 (runner 自动喂值)
│   ├── 08_type.zt          # type() 类型名
│   └── 09_conversions.zt   # int()/float()/str() 转换
├── module/                 # 模块系统测试
│   ├── mod_a.zt            # 被导入模块 A
│   ├── mod_b.zt            # 被导入模块 B (依赖 A)
│   ├── mod_c.zt            # 被导入模块 C (类导出)
│   └── mod_main.zt         # 主模块 (导入 A, B, C)
├── integration/            # 集成测试
│   ├── 01_fibonacci.zt     # 斐波那契 (迭代+递归)
│   ├── 02_sort.zt          # 冒泡排序
│   ├── 03_linked_list.zt   # 链表 (类实现)
│   ├── 04_count_words.zt   # 字符串和映射
│   ├── 05_calculator.zt    # 计算器 (方法链)
│   ├── 06_hanoi.zt         # 汉诺塔 (递归)
│   └── 07_prime.zt         # 埃氏筛 (数组)
├── gc/                     # GC 测试 (见下方 "GC 测试" 一节)
    ├── 01_young_churn.zt   # 新生代分配压力下基本正确性
    ├── 02_retained_structure.zt # 保留结构 (链表/树) 跨 GC 存活
    ├── 03_old_young.zt     # 老年代对象引用新生代 (remembered set)
    ├── 04_cycles.zt        # 循环引用图跨 GC 存活
    ├── 05_strings.zt       # StrObj 拼接 / StrObj 作为 Map 键 / 大字符串
    ├── 06_instances.zt     # 继承实例 churn, 字段与方法分派
    ├── 07_recursion.zt     # 深递归: 栈帧局部变量为根
    ├── 08_iterators.zt     # 迭代器跨 GC 存活
    ├── 09_globals_modules.zt # 模块级全局 (含跨模块) 跨 GC 存活
    ├── 10_reclaim.zt       # 有界堆下回收验证 (-i 8 -m 128)
    ├── 11_oom.zt           # 超限堆 → 干净报错退出 (exit 2, -i 8 -m 64)
    ├── 12_heap_growth.zt   # 堆增长 (-i 4 -m 1024)
    ├── 13_determinism.zt   # 不同堆配置下输出一致 (多参数对比)
    ├── 14_map_keys.zt      # 任意类型键 (含对象身份键) 跨 GC 存活
    ├── gc_mod.zt           # 09 的辅助模块 (不作为测试运行)
    ├── run_gc.sh           # GC 测试运行脚本 (bash)
    └── run_gc.ps1          # GC 测试运行脚本 (powershell)
└── cpp/                     # C++ 互操作测试 (见下方 "C++ 互操作测试" 一节)
    ├── CMakeLists.txt       # 子项目 (由根 CMakeLists.txt add_subdirectory 纳入)
    ├── cpp_interop_test.cpp # C++ 测试宿主程序 (链接 zeta_core)
    ├── native_function.zt   # Zeta 调用注册的原生函数
    ├── native_class.zt      # Zeta 调用注册的原生类
    ├── userdata.zt          # Zeta 使用 UserData 字段/方法
    ├── zeta_function.zt     # 定义 Zeta 函数供 C++ 调用
    ├── zeta_class.zt        # 定义 Zeta 类供 C++ 调用方法
    ├── zeta_global.zt       # 定义 Zeta 全局供 C++ 读写
    └── run_cpp.sh           # C++ 互操作测试运行脚本 (bash)
```

## 运行测试

```bash
# 单个测试
./build/bin/zeta tests/lex/01_integer_literals.zt

# 批量运行 (bash) - 自动检查每个测试的输出 (PASS/FAIL + 汇总)
bash tests/test.sh

# 同时打印每个测试的原始输出
bash tests/test.sh v

# 清理 tests/ 下所有 *.ztc / *.dump 文件
bash tests/test.sh clear

# 批量运行 (powershell)
powershell -File tests/test.ps1

# 模块测试
./build/bin/zeta tests/module/mod_main.zt

# C++ 互操作测试 (需先 cmake --build build 构建宿主程序)
bash tests/cpp/run_cpp.sh
```

## 测试约定

- 每个测试包含 `main()` 函数作为入口。
- 使用内置函数 `assert()` 验证, 而不是手动维护 pass/fail 计数。
- **`assert()` 只接受 Bool 类型的条件**: 非 Bool 会报 `[Runtime Error][line N]: Assert: condition must be a boolean`。因此需要把表达式转为比较/`is`/`check()` 等 Bool 形式后再断言 (注意 `&&`/`||` 返回的是操作数值本身, 不一定为 Bool)。
- 断言失败时 VM 打印 `[Runtime Error][line N]: Assertion failed` 并立即终止, 不会打印汇总行。
- 所有断言通过后, 输出类似 `tests_name: all passed` 的汇总行。
- 退出码约定: `0` = 成功, `1` = 本地错误, `2` = VM 异常 (如堆超限), `3` = 运行时错误 (如断言失败)。`test.sh` / `test.ps1` 对每个普通用例同时要求退出码为 `0` 且输出含 `all passed`。
- `builtin/01_print.zt` 校验 `print()` 的精确输出: 其输出须与 `tests/builtin/01_print.expected` 逐字节一致 (由 `test.sh` 比对)。
- `builtin/07_input.zt` 读取标准输入: `test.sh` 会自动喂入一行输入, 再检查输出 (输入为空时 `input()` 返回 null, 不会打印 "all passed", 判定失败)。
- `super.method()` 的语义是"跳过当前方法所属的类, 从父类开始向上查找", 支持任意层数的继承链 (见 `class/06_super.zt`); 调用祖父类的方法也可以直接用类名调用, 如 `B.who(instance)`。

## GC 测试 (`tests/gc/`)

GC 测试是内存压力下的黑盒测试: 通过大量分配触发垃圾回收, 再校验保留数据的内容正确性。运行脚本按各文件声明的 `// EXPECT:` 判定成败 (默认: 退出码为 `0` 且输出包含 `all passed`。运行时错误现在以退出码 `3` 退出, OOM (VM 异常) 以 `2` 退出; 输出检查仍是关键, 见下)。

### 文件头约定

每个 `tests/gc/[0-9]*.zt` 可在文件开头声明 (均为 Zeta 注释, 故以 `//` 开头):

- `// ARGS: <vm 参数> [;; <vm 参数> ...]`: 声明运行该测试的 VM 堆参数 (对应 `-i`/`-m` 等 CLI 选项)。多组参数以 `;;` 分隔; 此时脚本会每组各跑一次, 并检查**各组输出逐字节一致** (确定性检查: GC 调度不应影响结果)。无该注释时使用默认堆参数。
- `// EXPECT: all_passed | out_of_memory`: 判定方式, 默认 `all_passed` (退出码 0 且输出包含 "all passed")。`out_of_memory` 要求退出码为 2 且输出包含 "Heap limit exceeded": 堆达到 `-m` 上限时 VM 抛出 `VMException`, `main()` 捕获后打印错误信息并以 2 退出 (退出码约定见 `src/main.cpp`)。

`tests/gc/gc_mod.zt` 是 `09_globals_modules.zt` 的辅助模块 (被 import), 不属于测试用例, 通配符 `[0-9]*.zt` 会将其排除。

### 运行方式

```bash
bash tests/gc/run_gc.sh       # 全部 GC 测试 (bash)
# powershell -File tests/gc/run_gc.ps1
```

`bash tests/test.sh` 和 `tests/test.ps1` 已在末尾接入 GC 测试。

## C++ 互操作测试 (`tests/cpp/`)

C++ 互操作测试用**链接 `zeta_core` 的 C++ 宿主程序** (`cpp_interop_test`) 验证 `src/vm/vm.h` 中面向 C++ 宿主的公共接口: `registerFunction` / `registerNativeClass` / `registerNativeMethod` / `call` / `callMethod` / `borrowUserData` / `internString` / 临时根 (`pushTempRoot`/`popTempRoot`) / 栈操作 (`push`/`pop`/`peek`) / 全局变量读写 (`findGlobal`/`getGlobal`/`setGlobal`) / 对象创建 (`newInstance`/`newArray`/`newMap`/`newStrObj`)。Zeta 侧测试代码为同目录下的 `*.zt` 文件, 由宿主程序通过 `compileModule` 编译。

`tests/cpp/` 是独立 CMake 子项目, 由根 `CMakeLists.txt` 通过 `add_subdirectory(tests/cpp)` 纳入; 构建后产出 `build/bin/cpp_interop_test`。宿主程序通过编译期宏 `CPP_TEST_DIR` 定位配套 `.zt` 文件, 与运行时工作目录无关。

### 运行方式

```bash
cmake --build build            # 构建 (含 cpp_interop_test)
bash tests/cpp/run_cpp.sh      # 运行全部 C++ 互操作测试
```

判定约定与其他测试一致: 全部通过时宿主程序打印 `cpp interop: all passed (N/N)` 且退出码为 `0`; `run_cpp.sh` 据此判定 PASS/FAIL。

### 文件说明

- `cpp_interop_test.cpp`: 测试宿主程序, 内含极简断言计数与各用例。
- `native_function.zt` / `native_class.zt`: Zeta 调用 C++ 注册的原生函数/类。
- `userdata.zt`: Zeta 通过 `make_point()` 获取 UserData, 走字段读写与方法调用。
- `zeta_function.zt` / `zeta_class.zt` / `zeta_global.zt`: 定义 Zeta 函数/类/全局, 供 C++ 宿主直接调用/读写。
