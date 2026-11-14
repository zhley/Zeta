#include "compiler.h"

#include <bit>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <iostream>
#include <filesystem>

#include "bytecode.h"
#include "translate.h"
#include "syntax.tab.hpp"
#include "error.h"
#include "config.h"

void yyrestart(FILE*);

namespace Zeta {

std::unique_ptr<Module> compile_module(const std::string& path, std::string* out_error){
    FILE* file = fopen(path.c_str(), "r");
    if(!file){
        REPORT_SYSTEM_ERROR("Failed to open file '{}'", path);
        goto ERROR;
    } else {
        yyrestart(file);
        std::unique_ptr<AST::Program> root;
        Parser parser(root);
        parser.parse();
        if(CompileErrorCollector::get().has_errors()) goto ERROR;
        Translator translator;
        std::unique_ptr<Module> module = translator.translate(root.get());
        if(CompileErrorCollector::get().has_errors()) goto ERROR;
        module->name = std::filesystem::canonical(path).replace_extension("").string();
        fclose(file);
        return module;
    }

    ERROR:
    if(file){
        fclose(file);
    }
    if(out_error){
        *out_error = CompileErrorCollector::get().get_all_as_string();
    }else{
        CompileErrorCollector::get().print_all();
    }
    CompileErrorCollector::get().clear();
    return nullptr;
}

struct FileHeader{
    char magic[4];
    uint8_t version_major;
    uint8_t version_minor;
    uint16_t flags; // reserved
};

// TODO: 统一大小端, 包括 bytecode 内部的 uint32_t

void serialize_module(const Module* module, const std::string& path, std::string* out_error){
    FILE* file = fopen(path.c_str(), "wb");
    if(!file){
        if(out_error) *out_error = std::format("Failed to open file '{}' for writing", path);
        return;
    }

    // header
    FileHeader header = {
        {'z', 'e', 't', 'a'},
        ZETA_VERSION_MAJOR,
        ZETA_VERSION_MINOR,
        0
    };
    fwrite(&header.magic, sizeof(header.magic), 1, file);
    fwrite(&header.version_major, sizeof(header.version_major), 1, file);
    fwrite(&header.version_minor, sizeof(header.version_minor), 1, file);
    fwrite(&header.flags, sizeof(header.flags), 1, file);

    std::string name = std::filesystem::path(module->name).stem().string();
    uint32_t name_len = static_cast<uint32_t>(name.size());
    fwrite(&name_len, sizeof(name_len), 1, file);
    fwrite(name.data(), 1, name.size(), file);

    std::vector<std::string> string_table;
    std::unordered_map<std::string, uint32_t> string_index_map;
    auto get_string_index = [&string_table, &string_index_map](const std::string& str) -> uint32_t {
        auto it = string_index_map.find(str);
        if(it != string_index_map.end()){
            return it->second;
        }else{
            uint32_t index = static_cast<uint32_t>(string_table.size());
            string_table.push_back(str);
            string_index_map[str] = index;
            return index;
        }
    };

    std::vector<uint8_t> buffer;
    auto write_uint32 = [&buffer](uint32_t v){
        buffer.resize(buffer.size() + 4);
        std::memcpy(buffer.data() + buffer.size() - 4, &v, 4);
    };
    auto write_uint64 = [&buffer](uint64_t v){
        buffer.resize(buffer.size() + 8);
        std::memcpy(buffer.data() + buffer.size() - 8, &v, 8);
    };
    auto write_compile_value = [&](auto&& self, const CompileValue& val) -> void {
        buffer.push_back(static_cast<uint8_t>(val.type));
        switch(val.type){
            case CompileValue::Type::Null:
                break;
            case CompileValue::Type::Int:
                write_uint64(std::bit_cast<uint64_t>(val.int_value));
                break;
            case CompileValue::Type::Float:
                write_uint64(std::bit_cast<uint64_t>(val.float_value));
                break;
            case CompileValue::Type::Bool:
                buffer.push_back(val.bool_value ? 1 : 0);
                break;
            case CompileValue::Type::String: {
                uint32_t str_idx = get_string_index(*val.str_value);
                write_uint32(str_idx);
                break;
            }
            case CompileValue::Type::Array: {
                write_uint32(val.array_value->size());
                for(const auto& elem : *val.array_value){
                    self(self, elem);
                }
                break;
            }
            case CompileValue::Type::Map: {
                write_uint32(val.map_value->size());
                for(const auto& [key, value] : *val.map_value){
                    uint32_t key_idx = get_string_index(key);
                    write_uint32(key_idx);
                    self(self, value);
                }
                break;
            }
            case CompileValue::Type::Function: {
                write_uint32(val.func_value->proto_index);
                break;
            }
            case CompileValue::Type::Class: {
                write_uint32(get_string_index(val.class_value->name));
                write_uint32(get_string_index(val.class_value->base.first));
                write_uint32(get_string_index(val.class_value->base.second));
                write_uint32(val.class_value->fields.size());
                for(const auto& [field_name, field_val] : val.class_value->fields){
                    write_uint32(get_string_index(field_name));
                    self(self, field_val);
                }
                write_uint32(val.class_value->methods.size());
                for(const auto& [method_name, method_val] : val.class_value->methods){
                    write_uint32(get_string_index(method_name));
                    write_uint32(method_val.proto_index);
                }
                break;
            }
            default:
                assert(false);
                break;
        }
    };

    // imports
    write_uint32(static_cast<uint32_t>(module->imports.size()));
    for(const auto& import : module->imports){
        uint32_t str_idx = get_string_index(import);
        write_uint32(str_idx);
    }

    // global symbols
    write_uint32(static_cast<uint32_t>(module->global_syms.size()));
    for(const auto& [sym_name, sym] : module->global_syms){
        uint32_t str_idx = get_string_index(sym_name);
        write_uint32(str_idx);
        buffer.push_back(static_cast<uint8_t>(sym.valid));
        buffer.push_back(static_cast<uint8_t>(sym.is_mutable));
        write_compile_value(write_compile_value, sym.init_value);
        write_uint32(static_cast<uint32_t>(sym.relocations.size()));
        for(const auto& rel : sym.relocations){
            write_uint32(rel.proto_index);
            write_uint32(rel.bytecode_offset);
        }
    }

    // external symbols
    write_uint32(static_cast<uint32_t>(module->external_syms.size()));
    for(const auto& esym : module->external_syms){
        write_uint32(get_string_index(esym.name));
        write_uint32(get_string_index(esym.module_name));
        write_uint32(static_cast<uint32_t>(esym.relocations.size()));
        for(const auto& rel : esym.relocations){
            write_uint32(rel.proto_index);
            write_uint32(rel.bytecode_offset);
        }
    }

    // protos
    write_uint32(static_cast<uint32_t>(module->protos.size()));
    for(const auto& proto : module->protos){
        write_uint32(proto->index);
        write_uint32(proto->arity);
        write_uint32(proto->local_count);
        write_uint32(proto->max_stack_size);
        write_uint32(static_cast<uint32_t>(proto->bytecode.size()));
        buffer.resize(buffer.size() + proto->bytecode.size());
        std::memcpy(buffer.data() + buffer.size() - proto->bytecode.size(), proto->bytecode.data(), proto->bytecode.size());
        write_uint32(static_cast<uint32_t>(proto->constants.size()));
        for(const auto& constant : proto->constants){
            write_compile_value(write_compile_value, constant);
        }
        write_uint32(static_cast<uint32_t>(proto->line_info.size()));
        for(const auto& [offset, line] : proto->line_info){
            write_uint32(offset);
            write_uint32(line);
        }
    }

    // string table
    uint32_t string_table_size = static_cast<uint32_t>(string_table.size());
    fwrite(&string_table_size, sizeof(string_table_size), 1, file);
    for(const auto& str : string_table){
        uint32_t str_len = static_cast<uint32_t>(str.size());
        fwrite(&str_len, sizeof(str_len), 1, file);
        fwrite(str.data(), 1, str_len, file);
    }
    fwrite(buffer.data(), 1, buffer.size(), file);
    fclose(file);
}


// TODO: 可能需要做更多越界检查, 目前选择信任待解析文件, 假设其在生成后未被篡改.
std::unique_ptr<Module> deserialize_module(const std::string& path, std::string* out_error){
    FILE* file = fopen(path.c_str(), "rb");
    if (!file) {
        if (out_error) *out_error = std::format("Failed to open file '{}' for reading", path);
        return nullptr;
    }
    std::unique_ptr<Module> module = std::make_unique<Module>();

    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    rewind(file);
    uint8_t* buffer = static_cast<uint8_t*>(std::malloc(file_size));
    if (!buffer) {
        if (out_error) *out_error = std::format("Failed to allocate memory for reading file. This file[size: {}B] is too large.", file_size);
        fclose(file);
        return nullptr;
    }
    size_t read_size = fread(buffer, 1, file_size, file);
    if (read_size != static_cast<size_t>(file_size)) {
        if (out_error) *out_error = std::format("Failed to read file '{}'. Read {} bytes, expected {} bytes.", path, read_size, file_size);
        std::free(buffer);
        fclose(file);
        return nullptr;
    }

    uint8_t* ptr = buffer;

    // header
    FileHeader header;
    std::memcpy(&header.magic, ptr, sizeof(header.magic));
    ptr += sizeof(header.magic);
    std::memcpy(&header.version_major, ptr, sizeof(header.version_major));
    ptr += sizeof(header.version_major);
    std::memcpy(&header.version_minor, ptr, sizeof(header.version_minor));
    ptr += sizeof(header.version_minor);
    std::memcpy(&header.flags, ptr, sizeof(header.flags));
    ptr += sizeof(header.flags);
    if(std::memcmp(header.magic, "zeta", 4) != 0){
        if (out_error) *out_error = std::format("File '{}' is not a valid Zeta module. Invalid magic number.", path);
        std::free(buffer);
        fclose(file);
        return nullptr;
    }

    uint32_t name_len;
    std::memcpy(&name_len, ptr, sizeof(name_len));
    ptr += sizeof(name_len);
    module->name = std::string(reinterpret_cast<const char*>(ptr), name_len);
    ptr += name_len;
    std::string file_name = std::filesystem::path(path).stem().string();
    if(module->name != file_name){
        if (out_error) *out_error = std::format("Module name '{}' does not match file name '{}'.", module->name, file_name);
        std::free(buffer);
        fclose(file);
        return nullptr;
    }

    // string table
    std::vector<std::string> string_table;
    uint32_t string_table_size;
    std::memcpy(&string_table_size, ptr, sizeof(string_table_size));
    ptr += sizeof(string_table_size);
    string_table.reserve(string_table_size);
    for (uint32_t i = 0; i < string_table_size; ++i) {
        uint32_t str_len;
        std::memcpy(&str_len, ptr, sizeof(str_len));
        ptr += sizeof(str_len);
        string_table.emplace_back(reinterpret_cast<const char*>(ptr), str_len);
        ptr += str_len;
    }

    auto read_compile_value = [&ptr, &string_table](auto&& self) -> CompileValue {
        CompileValue val;
        CompileValue::Type type;
        std::memcpy(&type, ptr, sizeof(type));
        ptr += sizeof(type);
        switch(type){
            case CompileValue::Type::Null:
                break;
            case CompileValue::Type::Int:{
                int64_t int_value;
                std::memcpy(&int_value, ptr, sizeof(int_value));
                ptr += sizeof(int_value);
                val = CompileValue(int_value);
                break;
            }
            case CompileValue::Type::Float:{
                double float_value;
                std::memcpy(&float_value, ptr, sizeof(float_value));
                ptr += sizeof(float_value);
                val = CompileValue(float_value);
                break;
            }
            case CompileValue::Type::Bool:{
                bool bool_value = (*ptr++ != 0);
                val = CompileValue(bool_value);
                break;
            }
            case CompileValue::Type::String:{
                uint32_t str_idx;
                std::memcpy(&str_idx, ptr, sizeof(str_idx));
                ptr += sizeof(str_idx);
                val = CompileValue(string_table[str_idx]); 
                break;
            }
            case CompileValue::Type::Array:{
                uint32_t array_size;
                std::memcpy(&array_size, ptr, sizeof(array_size));
                ptr += sizeof(array_size);
                auto arr = new std::vector<CompileValue>();
                arr->reserve(array_size);
                for(uint32_t i = 0; i < array_size; ++i){
                    arr->push_back(self(self));
                }
                val = CompileValue(arr);
                break;
            }
            case CompileValue::Type::Map:{
                uint32_t map_size;
                std::memcpy(&map_size, ptr, sizeof(map_size));
                ptr += sizeof(map_size);
                auto m = new std::vector<std::pair<std::string, CompileValue>>();
                m->reserve(map_size);
                for(uint32_t i = 0; i < map_size; ++i){
                    uint32_t key_idx;
                    std::memcpy(&key_idx, ptr, sizeof(key_idx));
                    ptr += sizeof(key_idx);
                    std::string key = string_table[key_idx];
                    CompileValue value = self(self);
                    m->emplace_back(std::move(key), std::move(value));
                }
                val = CompileValue(m);
                break;
            }
            case CompileValue::Type::Function:{
                uint32_t proto_index;
                std::memcpy(&proto_index, ptr, sizeof(proto_index));
                ptr += sizeof(proto_index);
                auto func = new CompileFunction(proto_index);
                val = CompileValue(func);
                break;
            }
            case CompileValue::Type::Class:{
                CompileClass* cls = new CompileClass();
                uint32_t name_idx, base_first_idx, base_second_idx, field_count, method_count;
                std::memcpy(&name_idx, ptr, sizeof(name_idx));
                ptr += sizeof(name_idx);
                cls->name = string_table[name_idx];
                std::memcpy(&base_first_idx, ptr, sizeof(base_first_idx));
                ptr += sizeof(base_first_idx);
                std::memcpy(&base_second_idx, ptr, sizeof(base_second_idx));
                ptr += sizeof(base_second_idx);
                cls->base = {string_table[base_first_idx], string_table[base_second_idx]};
                std::memcpy(&field_count, ptr, sizeof(field_count));
                ptr += sizeof(field_count);
                cls->fields.reserve(field_count);
                for(uint32_t i = 0; i < field_count; ++i){
                    uint32_t field_name_idx;
                    std::memcpy(&field_name_idx, ptr, sizeof(field_name_idx));
                    ptr += sizeof(field_name_idx);
                    std::string field_name = string_table[field_name_idx];
                    CompileValue field_val = self(self);
                    cls->fields.emplace(std::move(field_name), std::move(field_val));
                }
                std::memcpy(&method_count, ptr, sizeof(method_count));
                ptr += sizeof(method_count);
                cls->methods.reserve(method_count);
                for(uint32_t i = 0; i < method_count; ++i){
                    uint32_t method_name_idx;
                    std::memcpy(&method_name_idx, ptr, sizeof(method_name_idx));
                    ptr += sizeof(method_name_idx);
                    std::string method_name = string_table[method_name_idx];
                    uint32_t proto_index;
                    std::memcpy(&proto_index, ptr, sizeof(proto_index));
                    ptr += sizeof(proto_index);
                    cls->methods.emplace(std::move(method_name), CompileFunction(proto_index));
                }
                val = CompileValue(cls);
                break;
            }
			default:
				assert(false);
				break;
		}
        return val;
	};

    // imports
    uint32_t import_count;
    std::memcpy(&import_count, ptr, sizeof(import_count));
    ptr += sizeof(import_count);
    module->imports.reserve(import_count);
    for (uint32_t i = 0; i < import_count; ++i) {
        uint32_t str_idx;
        std::memcpy(&str_idx, ptr, sizeof(str_idx));
        module->imports.push_back(string_table[str_idx]);
        ptr += sizeof(str_idx);
    }

    // global symbols
    uint32_t global_sym_count;
    std::memcpy(&global_sym_count, ptr, sizeof(global_sym_count));
    ptr += sizeof(global_sym_count);
    module->global_syms.reserve(global_sym_count);
    for (uint32_t i = 0; i < global_sym_count; ++i) {
        uint32_t str_idx;
        std::memcpy(&str_idx, ptr, sizeof(str_idx));
        std::string sym_name = string_table[str_idx];
        ptr += sizeof(str_idx);

        Symbol sym;
        sym.valid = *ptr++;
        sym.is_mutable = *ptr++;
        sym.init_value = read_compile_value(read_compile_value);
        uint32_t relocations_count;
        std::memcpy(&relocations_count, ptr, sizeof(relocations_count));
        ptr += sizeof(relocations_count);
        sym.relocations.reserve(relocations_count);
        for (uint32_t j = 0; j < relocations_count; ++j) {
            Pos pos;
            std::memcpy(&pos.proto_index, ptr, sizeof(pos.proto_index));
            ptr += sizeof(pos.proto_index);
            std::memcpy(&pos.bytecode_offset, ptr, sizeof(pos.bytecode_offset));
            ptr += sizeof(pos.bytecode_offset);
            sym.relocations.push_back(pos);
        }
        module->global_syms.emplace(std::move(sym_name), std::move(sym));
    }

    // external symbols
    uint32_t external_sym_count;
    std::memcpy(&external_sym_count, ptr, sizeof(external_sym_count));
    ptr += sizeof(external_sym_count);
    module->external_syms.reserve(external_sym_count);
    for (uint32_t i = 0; i < external_sym_count; ++i) {
        ExtSymbol esym;
        uint32_t name_idx, module_name_idx;
        std::memcpy(&name_idx, ptr, sizeof(name_idx));
        ptr += sizeof(name_idx);
        std::memcpy(&module_name_idx, ptr, sizeof(module_name_idx));
        ptr += sizeof(module_name_idx);
        esym.name = string_table[name_idx];
        esym.module_name = string_table[module_name_idx];

        uint32_t relocations_count;
        std::memcpy(&relocations_count, ptr, sizeof(relocations_count));
        ptr += sizeof(relocations_count);
        esym.relocations.reserve(relocations_count);
        for (uint32_t j = 0; j < relocations_count; ++j) {
            Pos pos;
            std::memcpy(&pos.proto_index, ptr, sizeof(pos.proto_index));
            ptr += sizeof(pos.proto_index);
            std::memcpy(&pos.bytecode_offset, ptr, sizeof(pos.bytecode_offset));
            ptr += sizeof(pos.bytecode_offset);
            esym.relocations.push_back(pos);
        }
        module->external_syms.push_back(std::move(esym));
    }

    // protos
    uint32_t proto_count;
    std::memcpy(&proto_count, ptr, sizeof(proto_count));
    ptr += sizeof(proto_count);
    module->protos.reserve(proto_count);
    for (uint32_t i = 0; i < proto_count; ++i) {
        auto proto = std::make_unique<Proto>();
        std::memcpy(&proto->index, ptr, sizeof(proto->index));
        ptr += sizeof(proto->index);
        std::memcpy(&proto->arity, ptr, sizeof(proto->arity));
        ptr += sizeof(proto->arity);
        std::memcpy(&proto->local_count, ptr, sizeof(proto->local_count));
        ptr += sizeof(proto->local_count);
        std::memcpy(&proto->max_stack_size, ptr, sizeof(proto->max_stack_size));
        ptr += sizeof(proto->max_stack_size);

        uint32_t bytecode_size;
        std::memcpy(&bytecode_size, ptr, sizeof(bytecode_size));
        ptr += sizeof(bytecode_size);
        proto->bytecode.resize(bytecode_size);
        std::memcpy(proto->bytecode.data(), ptr, bytecode_size);
        ptr += bytecode_size;

        uint32_t constants_count;
        std::memcpy(&constants_count, ptr, sizeof(constants_count));
        ptr += sizeof(constants_count);
        proto->constants.reserve(constants_count);
        for (uint32_t j = 0; j < constants_count; ++j) {
            proto->constants.push_back(read_compile_value(read_compile_value));
        }

        uint32_t line_info_count;
        std::memcpy(&line_info_count, ptr, sizeof(line_info_count));
        ptr += sizeof(line_info_count);
        proto->line_info.reserve(line_info_count);
        for (uint32_t j = 0; j < line_info_count; ++j) {
            uint32_t offset, line;
            std::memcpy(&offset, ptr, sizeof(offset));
            ptr += sizeof(offset);
            std::memcpy(&line, ptr, sizeof(line));
            ptr += sizeof(line);
            proto->line_info.emplace_back(offset, line);
        }

        module->protos.push_back(std::move(proto));
    }

    std::free(buffer);
    fclose(file);
    module->name = std::filesystem::canonical(path).replace_extension("").string();
    return module;
}

static void print_compile_value(std::ostream& os, const CompileValue& val, int indent = 2) {
    std::string pad(indent, ' ');
    switch (val.type) {
        case CompileValue::Type::Null:
            os << "null";
            break;
        case CompileValue::Type::Int:
            os << val.int_value;
            break;
        case CompileValue::Type::Float:
            os << val.float_value;
            break;
        case CompileValue::Type::Bool:
            os << (val.bool_value ? "true" : "false");
            break;
        case CompileValue::Type::String:
            os << std::format("\"{}\"", *val.str_value);
            break;
        case CompileValue::Type::Array:
            os << "[";
            if (val.array_value && !val.array_value->empty()) {
                os << "\n";
                for (size_t i = 0; i < val.array_value->size(); ++i) {
                    os << pad << "  ";
                    print_compile_value(os, (*val.array_value)[i], indent + 2);
                    if (i + 1 < val.array_value->size()) os << ",";
                    os << "\n";
                }
                os << pad;
            }
            os << "]";
            break;
        case CompileValue::Type::Map:
            os << "{";
            if (val.map_value && !val.map_value->empty()) {
                os << "\n";
                for (size_t i = 0; i < val.map_value->size(); ++i) {
                    os << pad << "  " << (*val.map_value)[i].first << ": ";
                    print_compile_value(os, (*val.map_value)[i].second, indent + 2);
                    if (i + 1 < val.map_value->size()) os << ",";
                    os << "\n";
                }
                os << pad;
            }
            os << "}";
            break;
        case CompileValue::Type::Function:
            os << std::format("<function proto={}>", val.func_value->proto_index);
            break;
        case CompileValue::Type::Class:
            os << std::format("<class {}>", val.class_value->name);
            break;
    }
}

static const char* opcode_name(uint8_t op) {
    switch (static_cast<Opcode>(op)) {
        case Opcode::Nop:         return "Nop";
        case Opcode::LoadConst:   return "LoadConst";
        case Opcode::LoadGlobal:  return "LoadGlobal";
        case Opcode::StoreGlobal: return "StoreGlobal";
        case Opcode::LoadVar:     return "LoadVar";
        case Opcode::StoreVar:    return "StoreVar";
        case Opcode::Add:         return "Add";
        case Opcode::Sub:         return "Sub";
        case Opcode::Mul:         return "Mul";
        case Opcode::Div:         return "Div";
        case Opcode::Mod:         return "Mod";
        case Opcode::Neg:         return "Neg";
        case Opcode::BitAnd:      return "BitAnd";
        case Opcode::BitOr:       return "BitOr";
        case Opcode::BitXor:      return "BitXor";
        case Opcode::BitNot:      return "BitNot";
        case Opcode::Shl:         return "Shl";
        case Opcode::Shr:         return "Shr";
        case Opcode::Not:         return "Not";
        case Opcode::Eq:          return "Eq";
        case Opcode::Neq:         return "Neq";
        case Opcode::Lt:          return "Lt";
        case Opcode::Gt:          return "Gt";
        case Opcode::Le:          return "Le";
        case Opcode::Ge:          return "Ge";
        case Opcode::Is:          return "Is";
        case Opcode::Jump:        return "Jump";
        case Opcode::JumpIfFalse: return "JumpIfFalse";
        case Opcode::JumpIfTrue:  return "JumpIfTrue";
        case Opcode::Ret:         return "Ret";
        case Opcode::Call:        return "Call";
        case Opcode::GetField:    return "GetField";
        case Opcode::SetField:    return "SetField";
        case Opcode::CallMethod:  return "CallMethod";
        case Opcode::IndexGet:    return "IndexGet";
        case Opcode::IndexSet:    return "IndexSet";
        case Opcode::Pop:         return "Pop";
        case Opcode::Dup:         return "Dup";
        case Opcode::CallBuiltin: return "CallBuiltin";
        case Opcode::Halt:        return "Halt";
        default:                  return "???";
    }
}

static const char* builtin_name(uint8_t id) {
    switch (static_cast<Builtin>(id)) {
        case Builtin::GetIter:  return "GetIter";
        case Builtin::IterNext: return "IterNext";
        case Builtin::NewArray: return "NewArray";
        case Builtin::NewMap:   return "NewMap";
        case Builtin::Print:    return "Print";
        case Builtin::Input:    return "Input";
        case Builtin::Error:    return "Error";
        case Builtin::Check:    return "Check";
        case Builtin::Intern:   return "Intern";
        default:                return "???";
    }
}

// TODO: 要更新
void print_module(const Module *module, const std::string &path){
    std::ofstream ofs(path);
    if (!ofs) {
        std::cerr << std::format("Failed to open file for writing: {}\n", path);
        return;
    }

    ofs << std::format("=== Module: {} ===\n\n", path);

    // ── Imports ──
    ofs << std::format("Imports ({}):\n", module->imports.size());
    for (size_t i = 0; i < module->imports.size(); ++i) {
        ofs << std::format("  [{}] \"{}\"\n", i, module->imports[i]);
    }
    ofs << "\n";

    // ── Global Symbols ──
    ofs << std::format("Global Symbols ({}):\n", module->global_syms.size());
    for (const auto& [name, sym] : module->global_syms) {
        ofs << std::format("  {}: {{\n", name);
        ofs << std::format("    mutable: {}\n", sym.is_mutable);
        ofs << "    initValue: ";
        print_compile_value(ofs, sym.init_value, 4);
        ofs << "\n";
        if (!sym.relocations.empty()) {
            ofs << std::format("    relocations ({}):\n", sym.relocations.size());
            for (const auto& pos : sym.relocations) {
                ofs << std::format("      proto={}, offset={}\n", pos.proto_index, pos.bytecode_offset);
            }
        }
        ofs << "  }\n";
    }
    ofs << "\n";

    // ── External Symbols ──
    ofs << std::format("External Symbols ({}):\n", module->external_syms.size());
    for (const auto& esym : module->external_syms) {
        ofs << std::format("  {}.{}:\n", esym.module_name.empty() ? "(any)" : esym.module_name, esym.name);
        for (const auto& pos : esym.relocations) {
            ofs << std::format("    proto={}, offset={}\n", pos.proto_index, pos.bytecode_offset);
        }
    }
    ofs << "\n";

    // ── Protos ──
    ofs << std::format("Protos ({}):\n", module->protos.size());
    for (const auto& proto : module->protos) {
        ofs << std::format("  Proto[{}]:\n", proto->index);
        ofs << std::format("    arity: {}\n", proto->arity);
        ofs << std::format("    localCount: {}\n", proto->local_count);
        ofs << std::format("    maxStackSize: {}\n", proto->max_stack_size);

        // Constants
        ofs << std::format("    constants ({}):\n", proto->constants.size());
        for (size_t i = 0; i < proto->constants.size(); ++i) {
            ofs << std::format("      [{}] ", i);
            print_compile_value(ofs, proto->constants[i], 8);
            ofs << "\n";
        }

        // Bytecode
        ofs << std::format("    bytecode ({} bytes):\n", proto->bytecode.size());
        uint32_t ip = 0;
        const auto& bc = proto->bytecode;
        while (ip < bc.size()) {
            uint8_t op = bc[ip];
            ofs << std::format("      {:04x}  {}", ip, opcode_name(op));

            switch (static_cast<Opcode>(op)) {
                case Opcode::LoadConst:
                case Opcode::LoadGlobal:
                case Opcode::StoreGlobal:
                case Opcode::LoadVar:
                case Opcode::StoreVar:
                case Opcode::GetField:
                case Opcode::SetField: {
                    uint32_t val;
                    std::memcpy(&val, &bc[ip + 1], 4);
                    ofs << std::format(" {}", val);
                    ip += 4;
                    break;
                }
                case Opcode::Jump:
                case Opcode::JumpIfFalse:
                case Opcode::JumpIfTrue: {
                    uint32_t target;
                    std::memcpy(&target, &bc[ip + 1], 4);
                    ofs << std::format(" -> {:04x}", target);
                    ip += 4;
                    break;
                }
                case Opcode::Call: {
                    uint8_t cnt = bc[ip + 1];
                    ofs << std::format(" argc={}", cnt);
                    ip += 1;
                    break;
                }
                case Opcode::CallMethod: {
                    uint8_t cnt = bc[ip + 1];
                    uint32_t name_idx;
                    std::memcpy(&name_idx, &bc[ip + 2], 4);
                    ofs << std::format(" argc={} nameIdx={}", cnt, name_idx);
                    ip += 5;
                    break;
                }
                case Opcode::CallBuiltin: {
                    uint8_t id = bc[ip + 1];
                    ofs << std::format(" {}", builtin_name(id));
                    ip += 1;
                    break;
                }
                default:
                    break;
            }

            ofs << "\n";
            ip += 1;
        }
        ofs << "\n";
    }
}

}
