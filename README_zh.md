# Zeta

[English](README.md) | 简体中文

Zeta 是一门轻量级、动态类型、可嵌入的通用编程语言，支持面向对象和函数式编程。其运行时是一个用 C++20 实现的、带分代垃圾回收的栈式字节码虚拟机。

## 特性

- 轻量级：Zeta 语法简单，易学易用，核心库仅六百多 KB，易于嵌入。
- 动态类型：类型信息存储在值中，在运行时处理，变量不具有类型，灵活性很高。
- 函数式编程：函数是第一类值。
- 面向对象：支持类、继承、多态等。
- 可扩展：Zeta 提供了丰富的扩展接口，可通过宿主语言实现功能，由 Zeta 调用。
- 可嵌入：Zeta 可作为脚本语言嵌入宿主程序，为宿主程序提供灵活的扩展能力。
- 自动内存管理：运行时采用高效的分代式垃圾回收器提供自动内存管理。
- 简单错误处理：Zeta 采用基于错误码的错误处理机制，提供了表示错误的值类型。
- 跨平台：Zeta 的源文件和字节码文件均可在不同平台上运行。

## 快速开始

### 获取解释器

首先你需要安装 Zeta 解释器，它负责执行 Zeta 代码。你可以从 [Releases](https://github.com/zhley/Zeta/releases) 页面下载适用于你操作系统的预编译二进制文件，或者[从源代码构建](#构建)。

### 第一个 Zeta 程序

创建一个名为 `hello.zt` 的文本文件，用编辑器打开，输入以下内容：

```zeta
fn main() {
    println("Hello, Zeta!");
}
```

保存文件后，运行解释器来执行这个程序：

```bash
./zeta hello.zt
```

你将看到输出：

```
Hello, Zeta!
```

## 开发

### 构建

构建 Zeta 需要准备以下依赖：

- C++20 编译器
- CMake 3.15+
- Ninja
- Flex 和 Bison

> 对于 Windows，你需要使用 win_flex/win_bison，可通过 `scripts/download_winflexbison.ps1` 安装。

获取源代码：

```bash
git clone https://github.com/zhley/Zeta.git
cd Zeta
```

执行构建：

```bash
cmake -S . -B build -G Ninja
cmake --build build
```

构建产物位于 `build/bin/zeta`。

### 运行测试

构建完成后，可以通过测试脚本运行测试：

```bash
tests/test.sh
```

在 Windows 上需要使用 git bash 来运行它。

关于测试的更多信息，请参阅 [测试](tests/README_zh.md)。

### 编辑器支持

如果你使用 VS Code 编写代码，可以安装 [Zeta 语言支持](https://github.com/zhley/vscode-zeta.git) 插件，获取更好的编程体验。

## 文档

- [语言参考手册](docs/reference-manual_zh.md)

## 许可证

[MIT](LICENSE)
