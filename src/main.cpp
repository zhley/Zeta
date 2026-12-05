#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "zeta/config.h"
#include "zeta/vm/vm.h"
#include "zeta/compiler/compiler.h"
#include "zeta/compiler/bytecode.h"

namespace {

enum class Subcommand {
    Run,
    Compile,
    Dump,
};

enum class InputFormat {
    Auto,
    Src,
    Bc,
};

void print_usage(const char* program) {
    std::cout
        << "Usage:\n"
        << "  " << program << " [run] <options> <file>\n"
        << "  " << program << " compile <options> <file>\n"
        << "  " << program << " dump <file>\n\n"
        << "Commands:\n"
        << "  run                 (default) run a .ztc bytecode file directly if the input\n"
        << "                      ends with .ztc, otherwise compile the source file and run\n"
        << "                      it without producing any intermediate files; the detection\n"
        << "                      can be overridden with -f/--format\n"
        << "  compile             compile a source file into a .ztc bytecode file\n"
        << "  dump                print a readable representation of the module to stdout,\n"
        << "                      the input is parsed with the same auto-detection as run\n\n"
        << "Run options:\n"
        << "  -ss, --stack-size <KiB>            set the VM stack size (default: " << ZETA_DEFAULT_STACK_SIZE << ")\n"
        << "  -ihs, --init-heap-size <KiB>       set the initial heap size (default: " << ZETA_DEFAULT_INIT_HEAP_SIZE << ")\n"
        << "  -mhs, --max-heap-size <KiB>        set the max heap size (default: unlimited)\n"
        << "  -p, --module-search-path <path>    add a module search path, can be given\n"
        << "                                     multiple times (default: none)\n"
        << "  -f, --format <src|bc>              force the input to be parsed as source or\n"
        << "                                     bytecode (default: auto detect by extension)\n\n"
        << "Compile options:\n"
        << "  -o, --output <file>                set the output file name (default: the input\n"
        << "                                     file name with a " << ZETA_BC_EXT << " extension)\n";
}

// Replace the extension of a source path with new_ext to get the default output
// path, e.g. "foo.zt" -> "foo.ztc"
std::string replace_extension(const std::string& path, const std::string& new_ext) {
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return path + new_ext;
    return path.substr(0, dot) + new_ext;
}

// Parses a strictly positive integer; every size option rejects 0, negative and
// out-of-range values.
bool parse_positive_size(const std::string& opt, const std::string& value, size_t& out) {
    try {
        if (!value.empty() && value[0] == '-') {
            std::cerr << "Option " << opt << " requires a positive value, got: " << value << std::endl;
            return false;
        }
        size_t pos = 0;
        unsigned long long parsed = std::stoull(value, &pos);
        if (pos != value.size()) {
            std::cerr << "Option " << opt << " requires an integer value, got: " << value << std::endl;
            return false;
        }
        if (parsed == 0) {
            std::cerr << "Option " << opt << " requires a positive value, got: " << value << std::endl;
            return false;
        }
        if (!std::in_range<size_t>(parsed)) {
            std::cerr << "Option " << opt << " is out of range, got: " << value << std::endl;
            return false;
        }
        out = static_cast<size_t>(parsed);
        return true;
    } catch (...) {
        std::cerr << "Option " << opt << " requires an integer value, got: " << value << std::endl;
        return false;
    }
}

bool parse_format(const std::string& opt, const std::string& value, InputFormat& out) {
    if (value == "src") {
        out = InputFormat::Src;
    } else if (value == "bc") {
        out = InputFormat::Bc;
    } else {
        std::cerr << "Option " << opt << " requires one of: src, bc; got: " << value << std::endl;
        return false;
    }
    return true;
}

bool take_option_value(int argc, char* argv[], int& i, const std::string& opt, const char* expected, std::string& out) {
    if (i + 1 >= argc) {
        std::cerr << "Option " << opt << " requires " << expected << std::endl;
        return false;
    }
    out = argv[++i];
    return true;
}

bool is_bytecode_path(const std::string& path) {
    return path.ends_with(ZETA_BC_EXT);
}

InputFormat resolve_format(InputFormat format, const std::string& path) {
    if (format != InputFormat::Auto) return format;
    return is_bytecode_path(path) ? InputFormat::Bc : InputFormat::Src;
}

// Loads a module from `path` using `format`; on failure `error` holds a
// ready-to-print message.
std::unique_ptr<Zeta::Module> load_module(const std::string& path, InputFormat format, std::string& error) {
    if (resolve_format(format, path) == InputFormat::Bc) {
        std::unique_ptr<Zeta::Module> module = Zeta::deserialize_module(path, &error);
        if (!error.empty()) error = "Failed to deserialize: " + error;
        return module;
    }
    std::unique_ptr<Zeta::Module> module = Zeta::compile_module(path, &error);
    if (!error.empty()) error = "Failed to compile: " + error;
    return module;
}

int run_module(const std::unique_ptr<Zeta::Module>& module, const Zeta::VM::Config& config) {
    if (config.init_heap_size > config.max_heap_size) {
        std::cerr << "Option --init-heap-size must not exceed --max-heap-size" << std::endl;
        return 1;
    }

    bool runtime_error_occurred = false;
    Zeta::VM::ErrorHandler handler = [&runtime_error_occurred](const Zeta::VM::Error& error) {
        if (error.is_vm_error()) {
            std::cerr << std::format("[VM][{} Error]: {}\n", Zeta::VM::Error::type_name(error.type), error.message);
        } else {
            std::cerr << std::format("[RT][{} Error][line {} in {}]: {}\n", Zeta::VM::Error::type_name(error.type), error.line, error.module_name, error.message);
        }
        runtime_error_occurred = true;
    };
    Zeta::VM vm(Zeta::VM::Config{config.stack_size, config.init_heap_size, config.max_heap_size, config.module_search_paths}, handler);
    if (!vm.load_module(module.get())) {
        return 1;
    }
    try {
        int main_index = vm.find_global(module->name, "main");
        if (main_index == -1) {
            std::cerr << std::format("Function main not found in module {}", module->name) << std::endl;
            return 1;
        }
        vm.push(vm.get_global(main_index));
        vm.call(0);
        vm.pop();
    } catch (const Zeta::VMException& e) {
        std::cerr << e.what() << std::endl;
        return 2;
    }
    if (runtime_error_occurred) return 3;
    return 0;
}

int run_command(const std::string& input_path, InputFormat format, const Zeta::VM::Config& config) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = load_module(input_path, format, error);
    if (!error.empty()) {
        std::cerr << error << std::endl;
        return 1;
    }
    return run_module(module, config);
}

int compile_command(const std::string& input_path, const std::string& output_path) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = load_module(input_path, InputFormat::Src, error);
    if (!error.empty()) {
        std::cerr << error << std::endl;
        return 1;
    }
    std::string out_path = output_path.empty() ? replace_extension(input_path, ZETA_BC_EXT) : output_path;
    Zeta::serialize_module(module.get(), out_path, &error);
    if (!error.empty()) {
        std::cerr << "Failed to serialize: " << error << std::endl;
        return 1;
    }
    return 0;
}

int dump_command(const std::string& input_path) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = load_module(input_path, InputFormat::Auto, error);
    if (!error.empty()) {
        std::cerr << error << std::endl;
        return 1;
    }
    Zeta::print_module(module.get());
    return 0;
}

} // namespace

// TODO: 支持通过动态链接引入原生模块 (原生类, 原生函数等). 将 C++ 书写的函数体编译成动态库, 然后
// 与 Zeta 字节码包装到一起组成一个 .ztc 模块, 通过 import 正常导入.

// exit code:
// 0: success
// 1: local error
// 2: zeta vm exception
// 3: zeta runtime error
int main(int argc, char* argv[]) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    std::string arg1 = argc > 1 ? argv[1] : "";
    if (arg1.empty() || arg1 == "-h" || arg1 == "--help") {
        print_usage(argv[0]);
        return arg1.empty() ? 1 : 0;
    }
    if (arg1 == "-v" || arg1 == "--version") {
        std::cout << "zeta " << ZETA_VERSION_STR << std::endl;
        return 0;
    }

    Subcommand subcommand = Subcommand::Run;
    int start = 1;
    if (argc > 1) {
        std::string first(argv[1]);
        if (first == "run") {
            subcommand = Subcommand::Run;
            start = 2;
        } else if (first == "compile") {
            subcommand = Subcommand::Compile;
            start = 2;
        } else if (first == "dump") {
            subcommand = Subcommand::Dump;
            start = 2;
        }
    }

    switch (subcommand) {
        case Subcommand::Run: {
            Zeta::VM::Config config;
            InputFormat format = InputFormat::Auto;
            std::string input_path;
            for (int i = start; i < argc; ++i) {
                std::string arg(argv[i]);
                if (arg == "-ss" || arg == "--stack-size") {
                    std::string value;
                    if (!take_option_value(argc, argv, i, arg, "a positive integer value (KiB)", value)) return 1;
                    if (!parse_positive_size(arg, value, config.stack_size)) return 1;
                } else if (arg == "-ihs" || arg == "--init-heap-size") {
                    std::string value;
                    if (!take_option_value(argc, argv, i, arg, "a positive integer value (KiB)", value)) return 1;
                    if (!parse_positive_size(arg, value, config.init_heap_size)) return 1;
                } else if (arg == "-mhs" || arg == "--max-heap-size") {
                    std::string value;
                    if (!take_option_value(argc, argv, i, arg, "a positive integer value (KiB)", value)) return 1;
                    if (!parse_positive_size(arg, value, config.max_heap_size)) return 1;
                } else if (arg == "-p" || arg == "--module-search-path") {
                    std::string value;
                    if (!take_option_value(argc, argv, i, arg, "a path", value)) return 1;
                    config.module_search_paths.push_back(value);
                } else if (arg == "-f" || arg == "--format") {
                    std::string value;
                    if (!take_option_value(argc, argv, i, arg, "one of: src, bc", value)) return 1;
                    if (!parse_format(arg, value, format)) return 1;
                } else if (!arg.empty() && arg[0] == '-') {
                    std::cerr << "Unknown option for run: " << arg << std::endl;
                    return 1;
                } else {
                    input_path = arg;
                }
            }
            if (input_path.empty()) {
                std::cerr << "Error: no input file" << std::endl << std::endl;
                print_usage(argv[0]);
                return 1;
            }
            return run_command(input_path, format, config);
        }
        case Subcommand::Compile: {
            std::string output_path;
            std::string input_path;
            for (int i = start; i < argc; ++i) {
                std::string arg(argv[i]);
                if (arg == "-o" || arg == "--output") {
                    if (!take_option_value(argc, argv, i, arg, "a file name", output_path)) return 1;
                } else if (!arg.empty() && arg[0] == '-') {
                    std::cerr << "Unknown option for compile: " << arg << std::endl;
                    return 1;
                } else {
                    input_path = arg;
                }
            }
            if (input_path.empty()) {
                std::cerr << "Error: no input file" << std::endl << std::endl;
                print_usage(argv[0]);
                return 1;
            }
            return compile_command(input_path, output_path);
        }
        case Subcommand::Dump: {
            std::string input_path;
            for (int i = start; i < argc; ++i) {
                std::string arg(argv[i]);
                if (!arg.empty() && arg[0] == '-') {
                    std::cerr << "Unknown option for dump: " << arg << std::endl;
                    return 1;
                }
                input_path = arg;
            }
            if (input_path.empty()) {
                std::cerr << "Error: no input file" << std::endl << std::endl;
                print_usage(argv[0]);
                return 1;
            }
            return dump_command(input_path);
        }
    }
    return 1;
}
