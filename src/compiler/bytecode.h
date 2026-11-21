#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <format>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>

namespace Zeta {

struct CompileFunction;
struct CompileClass;
struct CompileValue;

#define ZETA_SRC_EXT ".zt" // source file extension
#define ZETA_BC_EXT ".ztc" // bytecode file extension

// TODO: 加入一些 push 常量的指令提高效率, 比如PushInt, PushFloat, PushNull
enum class Opcode : uint8_t {
    Nop         = 0x00,
    // Mem
    LoadConst   = 0x01,
    LoadGlobal  = 0x02,
    StoreGlobal = 0x03,
    LoadVar     = 0x04,
    StoreVar    = 0x05,
    // Arithmetic
    Add         = 0x10,
    Sub         = 0x11,
    Mul         = 0x12,
    Div         = 0x13,
    Mod         = 0x14,
    Neg         = 0x15,
    BitAnd      = 0x16,
    BitOr       = 0x17,
    BitXor      = 0x18,
    BitNot      = 0x19,
    Shl         = 0x1A,
    Shr         = 0x1B,
    Not         = 0x1C,
    // Comparison
    Eq          = 0x20,
    Neq         = 0x21,
    Lt          = 0x22,
    Gt          = 0x23,
    Le          = 0x24,
    Ge          = 0x25,
    Is          = 0x26,
    // Control Flow
    Jump        = 0x30,
    JumpIfFalse = 0x31,
    JumpIfTrue  = 0x32,
    Ret         = 0x33,
    Call        = 0x34,
    // Object
    GetField    = 0x40, 
    SetField    = 0x41,
    CallMethod  = 0x42,
    SuperCall   = 0x43,
    IndexGet    = 0x44,
    IndexSet    = 0x45,
    // Misc
    Pop         = 0x50,
    Dup         = 0x51,
    CallBuiltin = 0x52,
    Halt        = 0xFF
};

// NOTE: A builtin must have an operand stack depth delta known at compile time.
enum class Builtin : uint8_t {
    GetIter     = 0x00,
    IterNext    = 0x01,
    NewArray    = 0x02,
    NewMap      = 0x03,
    Print       = 0x04,
    Println     = 0x05,
    Input       = 0x06,
    Error       = 0x07,
    Check       = 0x08,
    Intern      = 0x09,
    Type        = 0x0A,
    Int         = 0x0B,
    Float       = 0x0C,
    Str         = 0x0D,
    Assert      = 0x0E
};

struct BuiltinDesc {
    Builtin id;
    const char* func_name;
    int stack_delta;
};

// built-in function must also have a return value, although it may be null. 
inline constexpr BuiltinDesc kBuiltinTable[] = {
    {Builtin::GetIter, "iter", 0},
    {Builtin::IterNext, "next", 0},
    {Builtin::NewArray, "array", 0},
    {Builtin::NewMap, "map", 0},
    {Builtin::Print, "print", 0},
    {Builtin::Println, "println", 0},
    {Builtin::Input, "input", 1},
    {Builtin::Error, "error", 0},
    {Builtin::Check, "check", 0},
    {Builtin::Intern, "intern", 0},
    {Builtin::Type, "type", 0},
    {Builtin::Int, "int", 0},
    {Builtin::Float, "float", 0},
    {Builtin::Str, "str", 0},
    {Builtin::Assert, "assert", 0}
};
inline constexpr int kBuiltinTableSize = sizeof(kBuiltinTable) / sizeof(BuiltinDesc);

struct CompileFunction {
    uint32_t proto_index;
};

struct CompileClass {
    std::string name;
    std::pair<std::string, std::string> base; // <module_name, class_name>
    std::unordered_map<std::string, CompileValue> fields;
    std::unordered_map<std::string, CompileFunction> methods;
};

struct CompileValue{
    enum class Type : uint8_t {
        Null        = 0x00,
        Int         = 0x01,
        Float       = 0x02,
        Bool        = 0x03,
        String      = 0x04,
        Array       = 0x05,
        Map         = 0x06,
        Function    = 0x07,
        Class       = 0x08
    } type;
    union {
        int64_t int_value;
        double float_value;
        bool bool_value;
        std::string* str_value;
        std::vector<CompileValue>* array_value;
        std::vector<std::pair<std::string, CompileValue>>* map_value;
        CompileFunction* func_value;
        CompileClass* class_value;
    }; // TODO: 可改用 std::variant

    CompileValue() : type(Type::Null) {}
    CompileValue(int64_t i) : type(Type::Int), int_value(i) {}
    CompileValue(double f) : type(Type::Float), float_value(f) {}
    CompileValue(bool b) : type(Type::Bool), bool_value(b) {}
    CompileValue(const std::string& s) : type(Type::String), str_value(new std::string(s)) {}
    CompileValue(std::vector<CompileValue>* arr) : type(Type::Array), array_value(arr) {}
    CompileValue(std::vector<std::pair<std::string, CompileValue>>* m) : type(Type::Map), map_value(m) {}
    CompileValue(CompileFunction* f) : type(Type::Function), func_value(f) {}
    CompileValue(CompileClass* c) : type(Type::Class), class_value(c) {}
    ~CompileValue() {
        switch (type) {
            case Type::String:      delete str_value; break;
            case Type::Array:       delete array_value; break;
            case Type::Map:         delete map_value; break;
            case Type::Function:    delete func_value; break;
            case Type::Class:       delete class_value; break;
            default: break;
        }
    }
    CompileValue(const CompileValue& other) {
        type = other.type;
        switch (type) {
            case Type::Int:         int_value = other.int_value; break;
            case Type::Float:       float_value = other.float_value; break;
            case Type::Bool:        bool_value = other.bool_value; break;
            case Type::String:      str_value = new std::string(*other.str_value); break;
            case Type::Array:       array_value = new std::vector<CompileValue>(*other.array_value); break;
            case Type::Map:         map_value = new std::vector<std::pair<std::string, CompileValue>>(*other.map_value); break;
            case Type::Function:    func_value = new CompileFunction(*other.func_value); break;
            case Type::Class:       class_value = new CompileClass(*other.class_value); break;
            default: break;
        }
    }
    CompileValue& operator=(const CompileValue& other) {
        if (this == &other) return *this;
        this->~CompileValue();
        new (this) CompileValue(other);
        return *this;
    }
    CompileValue(CompileValue&& other) noexcept : type(other.type) {
        switch (type) {
            case Type::Int:         int_value = other.int_value; break;
            case Type::Float:       float_value = other.float_value; break;
            case Type::Bool:        bool_value = other.bool_value; break;
            case Type::String:      str_value = other.str_value; other.str_value = nullptr; break;
            case Type::Array:       array_value = other.array_value; other.array_value = nullptr; break;
            case Type::Map:         map_value = other.map_value; other.map_value = nullptr; break;
            case Type::Function:    func_value = other.func_value; other.func_value = nullptr; break;
            case Type::Class:       class_value = other.class_value; other.class_value = nullptr; break;
            default: break;
        }
    }
    CompileValue& operator=(CompileValue&& other) noexcept {
        if (this == &other) return *this;
        this->~CompileValue();
        new (this) CompileValue(std::move(other));
        return *this;
    }
    bool operator==(const CompileValue& other) const {
        if (type != other.type) return false;
        switch (type) {
            case Type::Null:        return true;
            case Type::Int:         return int_value == other.int_value;
            case Type::Float:       return float_value == other.float_value;
            case Type::Bool:        return bool_value == other.bool_value;
            case Type::String:      return *str_value == *other.str_value;
            case Type::Array:       return *array_value == *other.array_value;
            case Type::Map:         return *map_value == *other.map_value;
            case Type::Function:    return func_value->proto_index == other.func_value->proto_index;
            case Type::Class:       return class_value->name == other.class_value->name;
            default: return false;
        }
    }
};

struct Proto {
    uint32_t index;
    int arity = 0;
    int local_count = 0;
    int max_stack_size = 0; // max operand stack size
    std::vector<uint8_t> bytecode;
    std::vector<CompileValue> constants;
    std::vector<std::pair<uint32_t, uint32_t>> line_info; // <bytecode_offset, line_number>
};

struct Pos{
    uint32_t proto_index;
    uint32_t bytecode_offset;
};

struct Symbol{
    bool valid = false; // internal use only in compiler
    bool is_mutable;
    CompileValue init_value;
    std::vector<Pos> relocations;
};

struct ExtSymbol{
    std::string name;
    std::string module_name;
    std::vector<Pos> relocations;

    bool operator==(const ExtSymbol& other) const {
        return name == other.name && module_name == other.module_name;
    }
};

/**
 * @brief A compiled module.
 *
 * Produced by compile_module() or deserialize_module() and consumed by VM::load_module()
 * and serialize_module(). The module is owned by the caller and must stay alive until it
 * has been loaded; the VM keeps only the runtime data derived from it.
 */
struct Module{
    /// @brief Unique module identifier
    ///
    /// The module name is built from the file path with the extension removed, e.g.:
    /// - "/lib/zeta/math.zt" -> "/lib/zeta/math"
    /// - "C:\\lib\\zeta\\math.ztc" -> "C:\\lib\\zeta\\math"
    std::string name;
    /// @brief The module's imports, in the order they were declared.
    std::vector<std::string> imports;
    /// @brief Global symbols defined by this module, keyed by symbol name.
    std::unordered_map<std::string, Symbol> global_syms;
    /// @brief Symbols referenced by this module but defined elsewhere.
    std::vector<ExtSymbol> external_syms;
    /// @brief Function prototypes, in module-local index order.
    std::vector<std::unique_ptr<Proto>> protos;
};

// TODO: temp
inline void print_bytecode(const std::vector<uint8_t>& bytecode){
    auto read_uint32 = [&](uint32_t& ip) -> uint32_t {
        uint32_t v;
        std::memcpy(&v, &bytecode[ip], 4);
        ip += 4;
        return v;
    };
    auto read_byte = [&](uint32_t& ip) -> uint8_t {
        return bytecode[ip++];
    };

    uint32_t ip = 0;
    while (ip < bytecode.size()) {
        uint32_t start = ip;
        uint8_t op = bytecode[ip++];
        std::cout << std::format("  {:04x}  ", start);

        switch (static_cast<Opcode>(op)) {
            case Opcode::Nop:
                std::cout << "Nop\n";
                break;
            case Opcode::LoadConst:
                std::cout << std::format("LoadConst {}\n", read_uint32(ip));
                break;
            case Opcode::LoadGlobal:
                std::cout << std::format("LoadGlobal {}\n", read_uint32(ip));
                break;
            case Opcode::StoreGlobal:
                std::cout << std::format("StoreGlobal {}\n", read_uint32(ip));
                break;
            case Opcode::LoadVar:
                std::cout << std::format("LoadVar {}\n", read_uint32(ip));
                break;
            case Opcode::StoreVar:
                std::cout << std::format("StoreVar {}\n", read_uint32(ip));
                break;
            case Opcode::Add:
                std::cout << "Add\n";
                break;
            case Opcode::Sub:
                std::cout << "Sub\n";
                break;
            case Opcode::Mul:
                std::cout << "Mul\n";
                break;
            case Opcode::Div:
                std::cout << "Div\n";
                break;
            case Opcode::Mod:
                std::cout << "Mod\n";
                break;
            case Opcode::Neg:
                std::cout << "Neg\n";
                break;
            case Opcode::BitAnd:
                std::cout << "BitAnd\n";
                break;
            case Opcode::BitOr:
                std::cout << "BitOr\n";
                break;
            case Opcode::BitXor:
                std::cout << "BitXor\n";
                break;
            case Opcode::BitNot:
                std::cout << "BitNot\n";
                break;
            case Opcode::Shl:
                std::cout << "Shl\n";
                break;
            case Opcode::Shr:
                std::cout << "Shr\n";
                break;
            case Opcode::Not:
                std::cout << "Not\n";
                break;
            case Opcode::Eq:
                std::cout << "Eq\n";
                break;
            case Opcode::Neq:
                std::cout << "Neq\n";
                break;
            case Opcode::Lt:
                std::cout << "Lt\n";
                break;
            case Opcode::Gt:
                std::cout << "Gt\n";
                break;
            case Opcode::Le:
                std::cout << "Le\n";
                break;
            case Opcode::Ge:
                std::cout << "Ge\n";
                break;
            case Opcode::Is:
                std::cout << "Is\n";
                break;
            case Opcode::Jump:
                std::cout << std::format("Jump -> {:04x}\n", read_uint32(ip));
                break;
            case Opcode::JumpIfFalse:
                std::cout << std::format("JumpIfFalse -> {:04x}\n", read_uint32(ip));
                break;
            case Opcode::JumpIfTrue:
                std::cout << std::format("JumpIfTrue -> {:04x}\n", read_uint32(ip));
                break;
            case Opcode::Ret:
                std::cout << "Ret\n";
                break;
            case Opcode::Call: {
                uint8_t argc = read_byte(ip);
                std::cout << std::format("Call {}\n", argc);
                break;
            }
            case Opcode::GetField:
                std::cout << std::format("GetField {}\n", read_uint32(ip));
                break;
            case Opcode::SetField:
                std::cout << std::format("SetField {}\n", read_uint32(ip));
                break;
            case Opcode::CallMethod: {
                uint8_t argc = read_byte(ip);
                uint32_t name_idx = read_uint32(ip);
                std::cout << std::format("CallMethod {} {}\n", argc, name_idx);
                break;
            }
            case Opcode::IndexGet:
                std::cout << "IndexGet\n";
                break;
            case Opcode::IndexSet:
                std::cout << "IndexSet\n";
                break;
            case Opcode::Pop:
                std::cout << "Pop\n";
                break;
            case Opcode::Dup:
                std::cout << "Dup\n";
                break;
            case Opcode::CallBuiltin: {
                uint8_t id = read_byte(ip);
                const char* name = "???";
                for (const auto& bd : kBuiltinTable) {
                    if (static_cast<uint8_t>(bd.id) == id) { name = bd.func_name; break; }
                }
                std::cout << std::format("CallBuiltin {}\n", name);
                break;
            }
            case Opcode::Halt:
                std::cout << "Halt\n";
                break;
            default:
                std::cout << std::format("??? ({:#04x})\n", op);
                break;
        }
    }
}

} // namespace Zeta
