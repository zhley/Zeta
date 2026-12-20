# 测试

## 运行

运行测试前请先构建出 `zeta` 可执行文件，或指定已有的解释器路径。

```bash
tests/test.sh                       # 运行全部用例
tests/test.sh tests/stmt            # 只运行指定目录或文件
ZETA=/path/to/zeta tests/test.sh    # 指定解释器路径
```

脚本会调用解释器递归执行 `tests/` 下所有 `.zt` 文件（跳过 `cpp/` 和名字以 `mod` 开头的文件），随后执行 C++ 嵌入测试。

## 编写用例

在 `.zt` 文件开头用 `//` 注释声明参数，每行一个键值对：

| 键 | 值 |
| --- | --- |
| `IO` | 同目录下的 `.io` 文件名。该文件通过 `^^input:` 和 `^^output:` 定义标准输入和期望的标准输出 |
| `ARGS` | 传给解释器的参数。可多次声明，每次声明表示一轮，全部轮次都通过才算通过 |

所有用例退出码必须为 0。

示例：

```zeta
// IO: add.io
// ARGS: -ihs 8 -mhs 64
// ARGS: -ss 256
```

`add.io`：

```
^^input:
1
2
^^output:
3
```
