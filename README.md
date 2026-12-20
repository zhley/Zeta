# Zeta

English | [简体中文](README_zh.md)

Zeta is a lightweight, dynamically typed, embeddable general-purpose programming language supporting object-oriented and functional programming. Its runtime is a stack-based bytecode virtual machine with generational garbage collection, implemented in C++20.

## Features

- Lightweight: Zeta has simple syntax that is easy to learn and use, and the core library is just over 600 KB, making it easy to embed.
- Dynamically typed: type information is stored in values and handled at runtime; variables have no types, offering great flexibility.
- Functional programming: functions are first-class values.
- Object-oriented: supports classes, inheritance, polymorphism, and more.
- Extensible: Zeta provides rich extension interfaces, allowing functionality implemented in a host language to be called from Zeta.
- Embeddable: Zeta can be embedded in host programs as a scripting language, providing flexible extensibility.
- Automatic memory management: the runtime uses an efficient generational garbage collector for automatic memory management.
- Simple error handling: Zeta uses an error-code-based error handling mechanism and provides a value type for errors.
- Cross-platform: Zeta source files and bytecode files can run on different platforms.

## Quick Start

### Getting the Interpreter

First, install the Zeta interpreter, which executes Zeta code. You can download a prebuilt binary for your operating system from the [Releases](https://github.com/zhley/Zeta/releases) page, or [build from source](#build).

### Your First Zeta Program

Create a text file named `hello.zt`, open it in an editor, and enter the following:

```zeta
fn main() {
    println("Hello, Zeta!");
}
```

Save the file and run it with the interpreter:

```bash
./zeta hello.zt
```

You will see the output:

```
Hello, Zeta!
```

## Development

### Build

Building Zeta requires the following dependencies:

- A C++20 compiler
- CMake 3.15+
- Ninja
- Flex and Bison

> On Windows, you need win_flex/win_bison, which can be installed with `scripts/download_winflexbison.ps1`.

Get the source code:

```bash
git clone https://github.com/zhley/Zeta.git
cd Zeta
```

Build the project:

```bash
cmake -S . -B build -G Ninja
cmake --build build
```

The build output is located at `build/bin/zeta`.

### Running Tests

After building, run the tests with the test script:

```bash
tests/test.sh
```

On Windows, run it with Git Bash.

For more information about testing, see [Tests](tests/README_zh.md).

### Editor Support

If you use VS Code, install the [Zeta language support](https://github.com/zhley/vscode-zeta.git) extension for a better development experience.

## Documentation

- [Language Reference Manual](docs/reference-manual_zh.md)

## License

[MIT](LICENSE)
