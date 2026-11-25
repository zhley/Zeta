#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "zeta/config.h"
#include "zeta/vm/vm.h"
#include "zeta/compiler/compiler.h"
#include "zeta/compiler/bytecode.h"

namespace {

enum class Action {
    None,
    Compile,
    Run,
    Dump,
};

// VM startup parameters, corresponding to Zeta::VM::Config
struct RuntimeConfig {
    int stack_size = ZETA_DEFAULT_STACK_SIZE;         // KiB
    int init_heap_size = ZETA_DEFAULT_INIT_HEAP_SIZE; // KiB
    int max_heap_size = ZETA_DEFAULT_MAX_HEAP_SIZE;   // KiB
    std::vector<std::string> module_search_paths;
};

void print_usage(const char* program) {
    std::cout
        << "Usage: " << program << " <options> <file>\n\n"
        << "Options:\n"
        << "  -v, --version       print version number\n"
        << "  -h, --help          print this help message\n"
        << "  -c, --compile       compile a .zt source file into a .ztc bytecode file,\n"
        << "                      use -o/--output to specify the output file name\n"
        << "  -r, --run           run. If the input is a .ztc bytecode file, parse and\n"
        << "                      run it directly; otherwise treat it as a source file,\n"
        << "                      compile and then run it, without producing any\n"
        << "                      intermediate files\n"
        << "  -d, --dump          dump a .ztc bytecode file into a readable text file.\n"
        << "                      The default output file name is the input file name\n"
        << "                      with a .dump suffix appended, which can be overridden\n"
        << "                      with -o/--output\n"
        << "  -o, --output        specify the output file name (used with -c/--compile\n"
        << "                      and -d/--dump)\n"
        << "\n"
        << "VM startup parameters (only affect -r/--run):\n"
        << "  -s, --stack-size <KiB>            set the VM stack size (default: " << ZETA_DEFAULT_STACK_SIZE << ")\n"
        << "  -i, --init-heap-size <KiB>        set the initial heap size (default: " << ZETA_DEFAULT_INIT_HEAP_SIZE << ")\n"
        << "  -m, --max-heap-size <KiB>         set the max heap size (default: " << ZETA_DEFAULT_MAX_HEAP_SIZE << ")\n"
        << "  -p, --module-search-path <path>   add a module search path, can be given\n"
        << "                                    multiple times (default: none)\n";
}

// Replace the extension of a source path with new_ext to get the default output
// path, e.g. "foo.zt" -> "foo.ztc"
std::string replace_extension(const std::string& path, const std::string& new_ext) {
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return path + new_ext;
    return path.substr(0, dot) + new_ext;
}

// Parses a strictly positive integer; every size option rejects 0 and negative values.
bool parse_positive_int(const std::string& opt, const std::string& value, int& out) {
    try {
        size_t pos = 0;
        out = std::stoi(value, &pos);
        if (pos != value.size()) {
            std::cerr << "Option " << opt << " requires an integer value, got: " << value << std::endl;
            return false;
        }
        if (out <= 0) {
            std::cerr << "Option " << opt << " requires a positive value, got: " << value << std::endl;
            return false;
        }
        return true;
    } catch (...) {
        std::cerr << "Option " << opt << " requires an integer value, got: " << value << std::endl;
        return false;
    }
}

int compile_source(const std::string& src_path, const std::string& out_path) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = Zeta::compile_module(src_path, &error);
    if (!error.empty()) {
        std::cerr << "Failed to compile: " << error << std::endl;
        return 1;
    }
    Zeta::serialize_module(module.get(), out_path, &error);
    if (!error.empty()) {
        std::cerr << "Failed to serialize: " << error << std::endl;
        return 1;
    }
    return 0;
}

int run_module(const std::unique_ptr<Zeta::Module>& module, const RuntimeConfig& config) {
    if (config.max_heap_size > ZETA_DEFAULT_MAX_HEAP_SIZE) {
        std::cerr << "Option --max-heap-size must not exceed " << ZETA_DEFAULT_MAX_HEAP_SIZE << " KiB" << std::endl;
        return 1;
    }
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

int run_source(const std::string& src_path, const RuntimeConfig& config) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = Zeta::compile_module(src_path, &error);
    if (!error.empty()) {
        std::cerr << "Failed to compile: " << error << std::endl;
        return 1;
    }
    return run_module(module, config);
}

int run_bytecode(const std::string& bc_path, const RuntimeConfig& config) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = Zeta::deserialize_module(bc_path, &error);
    if (!error.empty()) {
        std::cerr << "Failed to deserialize: " << error << std::endl;
        return 1;
    }
    return run_module(module, config);
}

int dump_module(const std::string& bc_path, const std::string& out_path) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = Zeta::deserialize_module(bc_path, &error);
    if (!error.empty()) {
        std::cerr << "Failed to deserialize: " << error << std::endl;
        return 1;
    }
    Zeta::print_module(module.get(), out_path);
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
    Action action = Action::None;
    std::string input_path;
    std::string output_path;
    RuntimeConfig runtime_config;
    bool print_version = false;
    bool print_help = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "-v" || arg == "--version") {
            print_version = true;
        } else if (arg == "-h" || arg == "--help") {
            print_help = true;
        } else if (arg == "-c" || arg == "--compile") {
            action = Action::Compile;
        } else if (arg == "-r" || arg == "--run") {
            action = Action::Run;
        } else if (arg == "-d" || arg == "--dump") {
            action = Action::Dump;
        } else if (arg == "-o" || arg == "--output") {
            if (i + 1 >= argc) {
                std::cerr << "Option " << arg << " requires a file name" << std::endl;
                return 1;
            }
            output_path = argv[++i];
        } else if (arg == "-s" || arg == "--stack-size") {
            if (i + 1 >= argc) {
                std::cerr << "Option " << arg << " requires a positive integer value (KiB)" << std::endl;
                return 1;
            }
            if (!parse_positive_int(arg, argv[++i], runtime_config.stack_size)) return 1;
        } else if (arg == "-i" || arg == "--init-heap-size") {
            if (i + 1 >= argc) {
                std::cerr << "Option " << arg << " requires a positive integer value (KiB)" << std::endl;
                return 1;
            }
            if (!parse_positive_int(arg, argv[++i], runtime_config.init_heap_size)) return 1;
        } else if (arg == "-m" || arg == "--max-heap-size") {
            if (i + 1 >= argc) {
                std::cerr << "Option " << arg << " requires a positive integer value (KiB)" << std::endl;
                return 1;
            }
            if (!parse_positive_int(arg, argv[++i], runtime_config.max_heap_size)) return 1;
        } else if (arg == "-p" || arg == "--module-search-path") {
            if (i + 1 >= argc) {
                std::cerr << "Option " << arg << " requires a path" << std::endl;
                return 1;
            }
            runtime_config.module_search_paths.push_back(argv[++i]);
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << std::endl;
            return 1;
        } else {
            input_path = arg;
        }
    }

    if (print_version) {
        std::cout << ZETA_VERSION_STR << std::endl;
        return 0;
    }
    if (print_help) {
        print_usage(argv[0]);
        return 0;
    }
    if (input_path.empty()) {
        std::cerr << "Error: no input file" << std::endl << std::endl;
        print_usage(argv[0]);
        return 1;
    }

    switch (action) {
        case Action::Compile: {
            std::string out_path = output_path.empty() ? replace_extension(input_path, ZETA_BC_EXT) : output_path;
            return compile_source(input_path, out_path);
        }
        case Action::Run: {
            if (input_path.ends_with(ZETA_BC_EXT)) {
                return run_bytecode(input_path, runtime_config);
            }
            return run_source(input_path, runtime_config);
        }
        case Action::Dump: {
            std::string out_path = output_path.empty() ? input_path + ".dump" : output_path;
            return dump_module(input_path, out_path);
        }
        default: {
            // No action specified, run by default
            return run_source(input_path, runtime_config);
        }
    }
}
