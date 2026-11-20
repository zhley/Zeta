#include "vm.h"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <format>
#include <string_view>
#include <utility>

#include "compiler/bytecode.h"
#include "compiler/compiler.h"
#include "vm/gc.h"
#include "vm/value.h"

// NOTE: VM 不会校验编译模块的合法性, 假设所有输入的模块都是合法的, 任何不合预期的模块输入都使用断言终止

/*
TODO: 
todolist:
- 支持函数默认参数
- 支持闭包
- 支持序列化, export 注解
- 支持 JIT
*/

// TODO: 写一个静态分析器, 专门检查 C++ 代码中是否有变量在可能触发 GC 的过程之后使用了未更新的 VM 堆上指针.
// TODO: 报错打印栈帧
// TODO: 性能评测与优化

namespace Zeta {

#define ZETA_STRING(str) string_table_.get_pre_interned(StringTable::GET_PRE_INDEX(str))

VM::StringTable VM::string_table_;

VM::VM(Config config, ErrorHandler handler) : config_(config), error_handler_(handler) {
    stack_.base = static_cast<Value*>(std::malloc(config.stack_size * 1024));
    stack_.capacity = config.stack_size * 1024 / sizeof(Value);
    stack_.top = stack_.base;
    if(!stack_.base) {
        report_error("Failed to allocate initial stack", Error::Type::VMError);
        throw VMException(VMException::Type::OutOfMemory);
    }
    for(const auto& path : config.module_search_paths) {
        std::error_code ec;
        std::filesystem::path p = std::filesystem::canonical(path, ec);
        if(ec) {
            report_error(std::format("Invalid module search path: \"{}\" <{}>", path, ec.message()), Error::Type::VMError);
        }
    }
    gc_ = std::make_unique<GC>(this);
    push_native_frame(0);
}

VM::~VM() {
    std::free(stack_.base);
}

/*
同一个 VM 实例每个模块只会被加载一次, 所有模块共享运行时状态.

VM 可以显式加载多个模块, 在显式加载模块时会自动加载imports列表中未被加载的模块,
同时会处理模块内的外部符号重定位, 这个重定位只会依赖显式写在imports列表中的模块, 
也就是外部符号只会在imports列表中的模块中定义的全局符号中找.
比如模块A导入模块B, 模块B导入模块C, 模块A中只能使用模块B中的全局符号.

动态模块加载先不做, 如果最后有外部符号未处理直接报错.

对于未指定模块名的外部符号, 按照导入的顺序查找. 如果有多个模块都定义了该符号, 则使用第一个模块中的定义, 不建议开发者依赖这一特性, 这种情况应该使用别名来避免.
*/

// NOTE: import 应该写模块名而非路径 比如 import "/lib/zeta/math" 而不是 import "/lib/zeta/math.zt". 导入时会优先找 "lib/zeta/math.ztc", 再找 "lib/zeta/math.zt", 如果写的是"math.zt", 会找"math.zt.zt"

bool VM::load_module(const Module* module) {
    return import_module(module);
}

int VM::register_native_function(const std::string& name, NativeFunction func) {
    String* name_str = intern_string(name);
    uint32_t index = global_.size();
    global_.push_back(Value(func));
    registered_syms_[name] = {false, index};
    return index;
}

void VM::register_native_method(const std::string& method_name, NativeFunction method) {
    Value class_val = pop();
    if (class_val.type != Value::Type::Object || class_val.ptr_value->type() != Object::Type::Class) {
        report_error("registerNativeMethod() expects a Class object", Error::Type::RuntimeError);
        return;
    }
    Class* cls = static_cast<Class*>(class_val.ptr_value); 
    cls->methods_->set(intern_string(method_name), Value(method));
}

int VM::register_native_class(std::unique_ptr<NativeClass> native_type) {
    assert(native_type != nullptr);
    uint32_t index = global_.size();
    global_.push_back(Value(native_type.get()));
    registered_syms_[native_type->name()] = {false, index};
    native_classes_.push_back(std::move(native_type));
    return index;
}

// NOTE: 在当前帧上压入一个元素, 这可能会超出当前帧原定容量, 此时会自动扩展栈顶.
// 在没有外部干预的情况下, 函数栈帧都是一次性分配好的, 外部调用了 push() 才可能出现帧容量大于localCount + max_stack_size 的情况.
Value* VM::push(Value val) {
    Value* ret = cur_frame_->top++;
    if (cur_frame_->top > stack_.top) {
        if (stack_.top > stack_.base + stack_.capacity) {
            report_error("Stack overflow", Error::Type::VMError);
            throw VMException(VMException::Type::StackOverflow);
            return nullptr;
        }
        assert(cur_frame_->top == stack_.top + 1);
        stack_.top = cur_frame_->top;
    }
    *ret = val;
    return ret;
}

// NOTE: pop 过头会破坏栈结构, 调用方有责任保证安全性.
Value VM::pop() {
    assert(cur_frame_->top > cur_frame_->base);
    return *(--cur_frame_->top);
} 

// NOTE: 同样, pop 过头会破坏栈结构, 调用方有责任保证 count 不超过当前栈内元素个数.
void VM::pop(int count) {
    assert(cur_frame_->top - cur_frame_->base >= count);
    cur_frame_->top -= count;
}

// NOTE: offset <= -1. 修改不属于自己的元素是未定义行为, 也就是 offset 不能过小
Value* VM::peek(int offset) {
    assert(offset <= -1 && cur_frame_->top + offset >= cur_frame_->base);
    return cur_frame_->top + offset;
}

Value VM::get_local(uint32_t index) {
    return cur_frame_->base[index];
}

void VM::set_local(uint32_t index, Value val) {
    cur_frame_->base[index] = val;
}

int VM::find_global(const std::string& module_name, const std::string& global_name) {
    if(module_name.empty()) {
        auto it = registered_syms_.find(global_name);
        if(it != registered_syms_.end()) {
            return it->second.index;
        }
    } else {
        auto it = loaded_modules_.find(module_name);
        if(it != loaded_modules_.end()) {
            const ModuleInfo& module_info = it->second;
            auto sym_it = module_info.symbol_map.find(global_name);
            if(sym_it != module_info.symbol_map.end()) {
                return sym_it->second.index;
            }
        }
    }
    return -1;
}

Value VM::get_global(uint32_t index) {
    if(index >= global_.size()) {
        report_error(std::format("Global index {} out of bounds", index), Error::Type::RuntimeError);
        return Value::kError;
    }
    return global_[index];
}

void VM::set_global(uint32_t index, Value val) {
    if(index >= global_.size()) {
        report_error(std::format("Global index {} out of bounds", index), Error::Type::RuntimeError);
        return;
    }
    global_[index] = val;
}

void VM::call(int argc) {
    Value func_val = pop();
    if(func_val.type == Value::Type::Function) {
        if (argc != func_val.func_value->arity) {
            report_error(std::format("Function expects {} arguments, but {} were provided", func_val.func_value->arity, argc), Error::Type::RuntimeError);
            cur_frame_->top -= argc;
            push(Value::kError);
            return;
        }
        push_frame(func_val.func_value);
        StackFrame* prev_frame = cur_frame_ - 1;
        std::memcpy(cur_frame_->base, prev_frame->top - argc, argc * sizeof(Value));
        prev_frame->top -= argc;
        execute();
    } else if(func_val.type == Value::Type::NativeFunc) {
        push_native_frame(argc);
        StackFrame* prev_frame = cur_frame_ - 1;
        std::memcpy(cur_frame_->base, prev_frame->top - argc, argc * sizeof(Value));
        prev_frame->top -= argc;
        func_val.native_func_value(this, argc);
        Value ret_val = pop();
        pop_frame();
        push(ret_val);
    } else {
        report_error("call() expects a function", Error::Type::RuntimeError);
        push(Value::kError);
    }
}

void VM::call_method(const std::string& method_name, int argc) {
    String* method_name_str = intern_string(method_name);
    call_method(method_name_str, argc);
}

void VM::call_method(String* method_name, int argc) {
    Value obj_val = pop();
    if(obj_val.type == Value::Type::Object && obj_val.ptr_value->type_ == Object::Type::Instance) {
        Instance* inst = static_cast<Instance*>(obj_val.ptr_value);
        Class* cls = inst->cls_;
        while(cls) {
            auto method_val_opt = cls->methods_->get(method_name);
            if(method_val_opt.has_value()) {
                Value method_val = *method_val_opt;
                if(method_val.type == Value::Type::NativeFunc) {
                    push_native_frame(argc + 1);
                    cur_frame_->base[0] = obj_val;
                    StackFrame* prev_frame = cur_frame_ - 1;
                    std::memcpy(cur_frame_->base + 1, prev_frame->top - argc, argc * sizeof(Value));
                    prev_frame->top -= argc;
                    method_val.native_func_value(this, argc + 1);
                    Value ret_val = pop();
                    pop_frame();
                    push(ret_val);
                } else if(method_val.type == Value::Type::Function) {
                    if (argc != method_val.func_value->arity - 1) {
                        report_error(std::format("Method expects {} arguments, but {} were provided", method_val.func_value->arity - 1, argc), Error::Type::RuntimeError);
                        cur_frame_->top -= argc;
                        push(Value::kError);
                        return;
                    }
                    push_frame(method_val.func_value);
                    cur_frame_->base[0] = obj_val;
                    StackFrame* prev_frame = cur_frame_ - 1;
                    std::memcpy(cur_frame_->base + 1, prev_frame->top - argc, argc * sizeof(Value));
                    prev_frame->top -= argc;
                    execute();
                } else {
                    report_error(std::format("CallMethod: method \"{}\" is not a function", method_name->data_), Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                return;
            }
            cls = cls->base_;
        }
        report_error(std::format("CallMethod: method \"{}\" not found in class \"{}\" or its ancestors", method_name->data_, inst->cls_->name_->data_), Error::Type::RuntimeError);
        push(Value::kError);
    } else if(obj_val.type == Value::Type::Object && obj_val.ptr_value->type_ == Object::Type::UserData) {
        UserData* ud = static_cast<UserData*>(obj_val.ptr_value);
        push_native_frame(argc + 1);
        cur_frame_->base[0] = obj_val;
        StackFrame* prev_frame = cur_frame_ - 1;
        std::memcpy(cur_frame_->base + 1, prev_frame->top - argc, argc * sizeof(Value));
        prev_frame->top -= argc;
        ud->call_method(method_name, argc);
        Value ret_val = pop();
        pop_frame();
        push(ret_val);
    } else {
        report_error("callMethod() expects an instance or userdata", Error::Type::RuntimeError);
        push(Value::kError);
    }
}

void VM::new_instance(int argc) {
    Value class_val = pop();
    if (class_val.type == Value::Type::Object && class_val.ptr_value->type_ == Object::Type::Class) {
        gc_->lock();
        Class* cls = static_cast<Class*>(class_val.ptr_value);
        Instance* instance = gc_->allocate<Instance>(gc_.get(), cls);
        // call constructor if exists
        auto ctor_val_opt = cls->methods_->get(ZETA_STRING("_init"));
        if(ctor_val_opt.has_value()) {
            push(Value(instance));
            gc_->unlock();
            call_method(ZETA_STRING("_init"), argc);
        } else {
            if (argc > 0) {
                report_error("No constructor found, but arguments were provided", Error::Type::RuntimeError);
                cur_frame_->top -= argc;
            }
            push(Value(instance));
            gc_->unlock();
        }
    } else if (class_val.type == Value::Type::NativeClass) {
        Value* args = argc > 0 ? peek(-argc) : nullptr;
        UserData* ud = gc_->adopt(class_val.native_class_value, args, argc);
        pop(argc);
        push(ud ? Value(ud) : Value::kError);
    } else {
        report_error("newInstance() expects a class or userdata", Error::Type::RuntimeError);
        push(Value::kError);
    }
}

void VM::new_array() {
    gc_->lock();
    Array* arr = gc_->allocate<Array>(gc_.get());
    push(Value(arr));
    gc_->unlock();
}

void VM::new_array(int size) {
    gc_->lock();
    Array* arr = gc_->allocate<Array>(gc_.get(), size);
    push(Value(arr));
    gc_->unlock();
}

void VM::new_map() {
    gc_->lock();
    Map* map = gc_->allocate<Map>(gc_.get());
    push(Value(map));
    gc_->unlock();
}

void VM::new_str_obj(std::string_view str) {
    gc_->lock();
    StrObj* str_obj = gc_->allocate<StrObj>(gc_.get(), str.data(), str.length());
    push(Value(str_obj));
    gc_->unlock();
}

void VM::borrow_user_data(void* data) {
    assert(data != nullptr);
    Value type = pop();
    if (type.type != Value::Type::NativeClass) {
        report_error("borrowUserData() requires a NativeClass", Error::Type::RuntimeError);
        push(Value::kError);
        return;
    }
    assert(type.native_class_value != nullptr);
    UserData* ud = gc_->allocate<UserData>(data, type.native_class_value);
    push(Value(ud));
}

Value* VM::push_temp_root() {
    temp_roots_.push_back(std::make_unique<Value>(pop()));
    return temp_roots_.back().get();
}

void VM::pop_temp_root(Value* root) {
    auto it = std::find_if(temp_roots_.begin(), temp_roots_.end(), [root](const std::unique_ptr<Value>& ptr) {
        return ptr.get() == root;
    });
    if(it != temp_roots_.end()) {
        std::swap(*it, temp_roots_.back());
        temp_roots_.pop_back();
    } else {
        report_error("popTempRoot() called on a non-temp-root", Error::Type::RuntimeError);
    }
}

bool VM::import_module(const Module* module) {
    const std::string& module_name = module->name;
    if(loaded_modules_.find(module_name) != loaded_modules_.end()) {
        return true;
    }
    if(import_module_impl(module)) {
        return true;
    }
    // failed
    loaded_modules_.erase(module_name);
    return false;
}

bool VM::import_module_impl(const Module* module) {
    const std::string& module_name = module->name;
    ModuleInfo& module_info = loaded_modules_[module_name];
    module_info.proto_base_index = routines_.size();

    struct BaseClassPatch{
        std::string class_name;
        std::pair<std::string, std::string> base_class_names;
    };
    std::vector<BaseClassPatch> base_class_patches;

    auto make_value = [this, &module_info, &base_class_patches](auto&& self, const CompileValue& compile_value) {
        switch (compile_value.type) {
            case CompileValue::Type::Null: return Value();
            case CompileValue::Type::Int: return Value(compile_value.int_value);
            case CompileValue::Type::Float: return Value(compile_value.float_value);
            case CompileValue::Type::Bool: return Value(compile_value.bool_value);
            case CompileValue::Type::String: return Value(intern_string(*(compile_value.str_value)));
            case CompileValue::Type::Array: {
                Array* arr = gc_->allocate<Array>(gc_.get(), compile_value.array_value->size());
                for(int i = 0; i < compile_value.array_value->size(); i++) {
                    arr->set(i, self(self, (*compile_value.array_value)[i]));
                }
                return Value(arr);
            }
            case CompileValue::Type::Map: {
                Map* map = gc_->allocate<Map>(gc_.get(), compile_value.map_value->size());
                for(const auto& [key, val] : *compile_value.map_value) {
                    map->set(intern_string(key), self(self, val));
                }
                return Value(map);
            }
            case CompileValue::Type::Function: {
                uint32_t routine_index = module_info.proto_base_index + compile_value.func_value->proto_index;
                assert(routine_index < routines_.size());
                Routine* func = routines_[routine_index].get();
                return Value(func);
            }
            case CompileValue::Type::Class: {
                String* name = intern_string(compile_value.class_value->name);
                if(!compile_value.class_value->base.second.empty()){
                    base_class_patches.push_back({compile_value.class_value->name, compile_value.class_value->base});
                }
                Map* fields = gc_->allocate<Map>(gc_.get(), compile_value.class_value->fields.size());
                Map* methods = gc_->allocate<Map>(gc_.get(), compile_value.class_value->methods.size());
                for(const auto& [field_name, field_val] : compile_value.class_value->fields) {
                    fields->set(intern_string(field_name), self(self, field_val));
                }
                for(const auto& [method_name, method_val] : compile_value.class_value->methods) {
                    uint32_t routine_index = module_info.proto_base_index + method_val.proto_index;
                    assert(routine_index < routines_.size());
                    Routine* func = routines_[routine_index].get();
                    methods->set(intern_string(method_name), Value(func));
                }
                Class* cls = gc_->allocate<Class>(gc_.get(), name, nullptr, fields, methods);
                return Value(cls);
            }
            default: assert(false);
        }
        return Value();
    };

    for(auto& proto : module->protos) {
        auto routine = std::make_unique<Routine>();
        routine->bytecode = proto->bytecode;
        routine->line_info = proto->line_info;
        routine->module_name = module_name;
        routine->arity = proto->arity;
        routine->local_count = proto->local_count;
        routine->max_stack_size = proto->max_stack_size;
        routines_.push_back(std::move(routine));
    }
    for(int i = 0; i < module->protos.size(); i++) {
        auto& proto = module->protos[i];
        auto& routine = routines_[module_info.proto_base_index + i];
        for(const auto& const_val : proto->constants) {
            GCLockGuard lock(gc_.get());
            routine->constants.push_back(make_value(make_value, const_val));
        }
    }

    for(const auto& [sym_name, sym] : module->global_syms) {
        uint32_t index = global_.size();
        GCLockGuard lock(gc_.get());
        global_.push_back(make_value(make_value, sym.init_value));
        module_info.symbol_map[sym_name] = {sym.is_mutable, index};
        for(const auto& pos : sym.relocations) {
            uint32_t routine_index = module_info.get_routine_index(pos.proto_index);
            uint32_t offset = pos.bytecode_offset;
            assert(routine_index < routines_.size() && offset + 4 <= routines_[routine_index]->bytecode.size() && offset > 0);
            std::memcpy(routines_[routine_index]->bytecode.data() + offset, &index, 4);
            if (routines_[routine_index]->bytecode[offset - 1] == static_cast<uint8_t>(Opcode::StoreGlobal)) {
                if (!sym.is_mutable) {
                    report_error(std::format("Global symbol \"{}\" in module \"{}\" is not mutable, but a StoreGlobal instruction was generated for it", sym_name, module_name), Error::Type::VMError);
                }
            }
        }
    }
    std::vector<std::pair<std::string, std::string>> name_to_fullname;
    for(const auto& import : module->imports) {
        auto import_path = search_module_file(import, module_name);
        if(import_path.first.empty()) {
            report_error(std::format("Failed to find imported module: \"{}\" imported by \"{}\"", import, module_name), Error::Type::VMError);
            return false;
        }
        name_to_fullname.push_back({import, std::filesystem::path(import_path.first).replace_extension("").string()});
        if(!import_module(import_path.first, import_path.second)) {
            return false;
        }
    }
    for(const auto& ext_sym : module->external_syms) {
        ModuleInfo::Sym sym;
        if(ext_sym.module_name.empty()) {
            bool found = false;
            for(const auto& [import, import_path] : name_to_fullname) {
                const auto& sym_map = loaded_modules_[import_path].symbol_map;
                auto sym_it = sym_map.find(ext_sym.name);
                if(sym_it != sym_map.end()) {
                    sym = sym_it->second;
                    found = true;
                    break;
                }
            }
            auto sym_it = registered_syms_.find(ext_sym.name);
            if(sym_it != registered_syms_.end()) {
                sym = sym_it->second;
                found = true;
            }
            if(!found) {
                report_error(std::format("Failed to resolve external symbol: \"{}\" in module \"{}\"", ext_sym.name, module_name), Error::Type::VMError);
                return false;
            }
        } else {
            auto it = std::find_if(name_to_fullname.begin(), name_to_fullname.end(), [&ext_sym](const std::pair<std::string, std::string>& p) {
                return p.first == ext_sym.module_name;
            });
            assert(it != name_to_fullname.end());
            const auto& sym_map = loaded_modules_[it->second].symbol_map;
            auto sym_it = sym_map.find(ext_sym.name);
            if(sym_it == sym_map.end()) {
                report_error(std::format("Failed to resolve external symbol: \"{}\" in module \"{}\", module \"{}\" does not define the symbol", ext_sym.name, module_name, ext_sym.module_name), Error::Type::VMError);
                return false;
            }
            sym = sym_it->second;
        }
        for(const auto& pos : ext_sym.relocations) {
            uint32_t routine_index = module_info.get_routine_index(pos.proto_index);
            uint32_t offset = pos.bytecode_offset;
            assert(routine_index < routines_.size() && offset + 4 <= routines_[routine_index]->bytecode.size());
            uint32_t index = sym.index;
            std::memcpy(routines_[routine_index]->bytecode.data() + offset, &index, 4);
            if (routines_[routine_index]->bytecode[offset - 1] == static_cast<uint8_t>(Opcode::StoreGlobal)) {
                if (!sym.is_mutable) {
                    report_error(std::format("External symbol \"{}\" in module \"{}\" is not mutable, but a StoreGlobal instruction was generated for it", ext_sym.name, module_name), Error::Type::VMError);
                }
            }
        }
    }  
    // base class patch
    for(const auto& patch : base_class_patches) {
        ModuleInfo::Sym sym = module_info.symbol_map[patch.class_name];
        Value& class_val = global_[sym.index];
        assert(class_val.type == Value::Type::Object && class_val.ptr_value->type_ == Object::Type::Class);
        Class* cls = static_cast<Class*>(class_val.ptr_value);
        uint32_t base_idx;
        if(patch.base_class_names.first.empty()) {
            auto it = module_info.symbol_map.find(patch.base_class_names.second);
            if(it != module_info.symbol_map.end()) {
                base_idx = it->second.index;
            } else {
                bool found = false;
                for(const auto& [import, import_path] : name_to_fullname) {
                    const auto& sym_map = loaded_modules_[import_path].symbol_map;
                    auto sym_it = sym_map.find(patch.base_class_names.second);
                    if(sym_it != sym_map.end()) {
                        base_idx = sym_it->second.index;
                        found = true;
                        break;
                    }
                }
                auto sym_it = registered_syms_.find(patch.base_class_names.second);
                if(sym_it != registered_syms_.end()) {
                    base_idx = sym_it->second.index;
                    found = true;
                }
                if(!found) {
                    report_error(std::format("Failed to resolve base class: \"{}\" for class \"{}\" in module \"{}\"", patch.base_class_names.second, patch.class_name, module_name), Error::Type::VMError);
                    return false;
                }
            }
        } else {
            auto it = std::find_if(name_to_fullname.begin(), name_to_fullname.end(), [&patch](const std::pair<std::string, std::string>& p) {
                return p.first == patch.base_class_names.first;
            });
            assert(it != name_to_fullname.end());
            const auto& sym_map = loaded_modules_[it->second].symbol_map;
            auto sym_it = sym_map.find(patch.base_class_names.second);
            if(sym_it == sym_map.end()) {
                report_error(std::format("Failed to resolve base class: \"{}\" for class \"{}\" in module \"{}\", module \"{}\" does not define the class", patch.base_class_names.second, patch.class_name, module_name, patch.base_class_names.first), Error::Type::VMError);
                return false;
            }
            base_idx = sym_it->second.index;
        }
        Value& base_val = global_[base_idx];
        assert(base_val.type == Value::Type::Object && base_val.ptr_value->type_ == Object::Type::Class);
        gc_->write_barrier(cls, (Object**)(&cls->base_), base_val.ptr_value);
    }
    // bind each method routine to the class it is defined in, so that SuperCall
    // can resolve from the lexically containing class instead of the instance's class
    for(const auto& [sym_name, sym] : module->global_syms) {
        auto it = module_info.symbol_map.find(sym_name);
        if(it == module_info.symbol_map.end()) continue;
        Value& class_val = global_[it->second.index];
        if(class_val.type != Value::Type::Object || class_val.ptr_value->type_ != Object::Type::Class) continue;
        Class* cls = static_cast<Class*>(class_val.ptr_value);
        cls->methods_->for_each([cls](const String*, Value value) {
            if(value.type == Value::Type::Function) {
                value.func_value->owner_class = cls;
            }
        });
    }
    return true;
}

bool VM::import_module(const std::filesystem::path& path, bool is_src_file) {
    std::unique_ptr<Module> module;
    std::string error;
    if(is_src_file){
        module = compile_module(path.string(), &error);
        if(!module) {
            report_error(std::format("Failed to compile module from source file {}: {}", path.string(), error), Error::Type::VMError);
            return false;
        }
    } else {
        module = deserialize_module(path.string(), &error);
        if(!module) {
            report_error(std::format("Failed to deserialize module from {}: {}", path.string(), error), Error::Type::VMError);
            return false;
        }
    }
    return import_module(module.get());
}

std::pair<std::filesystem::path, bool> VM::search_module_file(const std::string& module_name, const std::filesystem::path& base_path) {
    auto try_find_file = [](const std::filesystem::path& path) -> std::pair<std::filesystem::path, bool> {
        auto bc_path = std::filesystem::path(path).concat(ZETA_BC_EXT);
        if(std::filesystem::exists(bc_path) && std::filesystem::is_regular_file(bc_path)) {
            return {bc_path, false};
        }
        auto src_path = std::filesystem::path(path).concat(ZETA_SRC_EXT);
        if(std::filesystem::exists(src_path) && std::filesystem::is_regular_file(src_path)) {
            return {src_path, true};
        }
        return {std::filesystem::path(), false};
    };

    std::filesystem::path candidate;
    std::pair<std::filesystem::path, bool> result;
    // 1. based on the directory of the importing module
    if (!base_path.empty()) {
        candidate = (base_path.parent_path() / module_name).lexically_normal();
        result = try_find_file(candidate);
        if(!result.first.empty()) {
            return result;
        }
    }
    // 2. absolute path or relative to current working directory
    candidate = std::filesystem::path(module_name);
    if(candidate.is_absolute()) {
        result = try_find_file(candidate);
        if(!result.first.empty()) {
            return result;
        }
    } else {
        candidate = (std::filesystem::current_path() / candidate).lexically_normal();
        result = try_find_file(candidate);
        if(!result.first.empty()) {
            return result;
        }
    }
    // 3. search in module search paths
    for(const auto& search_path : config_.module_search_paths) {
        candidate = (std::filesystem::path(search_path) / module_name).lexically_normal();
        result = try_find_file(candidate);
        if(!result.first.empty()) {
            return result;
        }
    }
    return {};
}

// TODO: 部分 if 分支可能需要调整顺序以优化性能.
void VM::execute() {
    int init_depth = stack_frames_.size();

#define READ_BYTE(val) (val = cur_frame_->routine->bytecode[cur_frame_->ip++])
#define READ_UINT32(val) { std::memcpy(&val, &(cur_frame_->routine->bytecode[cur_frame_->ip]), 4); cur_frame_->ip += 4; } 
#define PUSH(val) (*cur_frame_->top++ = val)
#define POP() (*--cur_frame_->top)
#define CALL_(func_val, argc) \
    if (func_val.type == Value::Type::Function) { \
        if (argc != func_val.func_value->arity) { \
            report_error(std::format("Function expects {} arguments, but {} were provided", func_val.func_value->arity, argc), Error::Type::RuntimeError); \
            cur_frame_->top -= argc; \
            push(Value::kError); \
            return; \
        } \
        push_frame(func_val.func_value); \
        StackFrame* prev_frame = cur_frame_ - 1; \
        std::memcpy(cur_frame_->base, prev_frame->top - argc, argc * sizeof(Value)); \
        prev_frame->top -= argc; \
    } else if (func_val.type == Value::Type::NativeFunc) { \
        push_native_frame(argc); \
        StackFrame* prev_frame = cur_frame_ - 1; \
        std::memcpy(cur_frame_->base, prev_frame->top - argc, argc * sizeof(Value)); \
        prev_frame->top -= argc; \
        func_val.native_func_value(this, argc); \
        Value ret_val = POP(); \
        pop_frame(); \
        PUSH(ret_val); \
    } 
#define CALL_FUNC(func_val, argc) \
    do { \
        CALL_(func_val, argc) else {\
            report_error("call() expects a function", Error::Type::RuntimeError); \
            push(Value::kError); \
            return; \
        } \
    } while(0)
#define CALL_METHOD_IMPL_(func_val, obj_val, argc, TAIL) \
    do { \
        if (func_val.type == Value::Type::Function) { \
            if (argc != func_val.func_value->arity - 1) { \
                report_error(std::format("Method expects {} arguments, but {} were provided", func_val.func_value->arity - 1, argc), Error::Type::RuntimeError); \
                push(Value::kError); \
                return; \
            } \
            push_frame(func_val.func_value); \
            cur_frame_->base[0] = obj_val; \
            StackFrame* prev_frame = cur_frame_ - 1; \
            std::memcpy(cur_frame_->base + 1, prev_frame->top - argc, argc * sizeof(Value)); \
            prev_frame->top -= argc; \
            TAIL; \
        } else if (func_val.type == Value::Type::NativeFunc) { \
            push_native_frame(argc + 1); \
            cur_frame_->base[0] = obj_val; \
            StackFrame* prev_frame = cur_frame_ - 1; \
            std::memcpy(cur_frame_->base + 1, prev_frame->top - argc, argc * sizeof(Value)); \
            prev_frame->top -= argc; \
            func_val.native_func_value(this, argc + 1); \
            Value ret_val = POP(); \
            pop_frame(); \
            PUSH(ret_val); \
        } else { \
            report_error(std::format("CallMethod: method is not a function"), Error::Type::RuntimeError); \
            push(Value::kError); \
            return; \
        } \
    } while(0)
#define CALL_METHOD(func_val, obj_val, argc) CALL_METHOD_IMPL_(func_val, obj_val, argc, /* no tail */)
#define CALL_METHOD_EXE(func_val, obj_val, argc) CALL_METHOD_IMPL_(func_val, obj_val, argc, execute())
#define CALL_USERDATA_METHOD(ud_val, method_name, argc) \
    do { \
        UserData* ud = static_cast<UserData*>((ud_val).ptr_value); \
        push_native_frame((argc) + 1); \
        cur_frame_->base[0] = (ud_val); \
        StackFrame* prev_frame = cur_frame_ - 1; \
        if ((argc) > 0) { \
            std::memcpy(cur_frame_->base + 1, prev_frame->top - (argc), (argc) * sizeof(Value)); \
            prev_frame->top -= (argc); \
        } \
        ud->call_method((method_name), (argc)); \
        Value ret_val = POP(); \
        pop_frame(); \
        PUSH(ret_val); \
    } while(0)

    while(true){
        uint8_t opcode;
        READ_BYTE(opcode);
        switch(static_cast<Opcode>(opcode)) {
            case Opcode::Nop: break;
            case Opcode::LoadConst: {
                uint32_t const_index;
                READ_UINT32(const_index);
                assert(const_index < cur_frame_->routine->constants.size());
                PUSH(cur_frame_->routine->constants[const_index]);
                break;
            }
            case Opcode::LoadGlobal: {
                uint32_t global_index;
                READ_UINT32(global_index);
                assert(global_index < global_.size());
                PUSH(global_[global_index]);
                break;
            }
            case Opcode::StoreGlobal: {
                uint32_t global_index;
                READ_UINT32(global_index);
                assert(global_index < global_.size());
                global_[global_index] = POP();
                break;
            }
            case Opcode::LoadVar: {
                uint32_t local_index;
                READ_UINT32(local_index);
                assert(local_index < cur_frame_->routine->local_count);
                PUSH(cur_frame_->base[local_index]);
                break;
            }
            case Opcode::StoreVar: {
                uint32_t local_index;
                READ_UINT32(local_index);
                assert(local_index < cur_frame_->routine->local_count);
                cur_frame_->base[local_index] = POP();
                break;
            }
            case Opcode::Add: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int) {
                    if(b.type == Value::Type::Int) {
                        PUSH(Value(a.int_value + b.int_value));
                        break;
                    } else if(b.type == Value::Type::Float) {
                        PUSH(Value(static_cast<double>(a.int_value) + b.float_value));
                        break;
                    }
                } else if(a.type == Value::Type::Float) {
                    if(b.type == Value::Type::Int) {
                        PUSH(Value(a.float_value + static_cast<double>(b.int_value)));
                        break;
                    } else if(b.type == Value::Type::Float) {
                        PUSH(Value(a.float_value + b.float_value));
                        break;
                    }
                } else if(a.is_string() && b.is_string()) {
                    GCLockGuard lock(gc_.get());
                    StrObj* str = gc_->allocate<StrObj>(gc_.get(), *a.as<std::string_view>(), *b.as<std::string_view>());
                    PUSH(Value(str));
                    break;
                }
                report_error("Unsupported operand types for Add", Error::Type::RuntimeError);
                push(Value::kError);
                return;
            }
            case Opcode::Sub: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value - b.int_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Float) {
                    PUSH(Value(a.float_value - b.float_value));
                } else if(a.type == Value::Type::Int && b.type == Value::Type::Float) {
                    PUSH(Value(static_cast<double>(a.int_value) - b.float_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Int) {
                    PUSH(Value(a.float_value - static_cast<double>(b.int_value)));
                } else {
                    report_error("Unsupported operand types for Sub", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Mul: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value * b.int_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Float) {
                    PUSH(Value(a.float_value * b.float_value));
                } else if(a.type == Value::Type::Int && b.type == Value::Type::Float) {
                    PUSH(Value(static_cast<double>(a.int_value) * b.float_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Int) {
                    PUSH(Value(a.float_value * static_cast<double>(b.int_value)));
                } else {
                    report_error("Unsupported operand types for Mul", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Div: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    if(b.int_value == 0) {
                        report_error("Division by zero", Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    PUSH(Value(a.int_value / b.int_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Float) {
                    PUSH(Value(a.float_value / b.float_value));
                } else if(a.type == Value::Type::Int && b.type == Value::Type::Float) {
                    PUSH(Value(static_cast<double>(a.int_value) / b.float_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Int) {
                    PUSH(Value(a.float_value / static_cast<double>(b.int_value)));
                } else {
                    report_error("Unsupported operand types for Div", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Mod: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    if(b.int_value == 0) {
                        report_error("Modulo by zero", Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    PUSH(Value(a.int_value % b.int_value));
                } else {
                    report_error("Unsupported operand types for Mod", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Neg: {
                Value a = POP();
                if(a.type == Value::Type::Int) {
                    PUSH(Value(-a.int_value));
                } else if(a.type == Value::Type::Float) {
                    PUSH(Value(-a.float_value));
                } else {
                    report_error("Unsupported operand type for Neg", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::BitAnd: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value & b.int_value));
                } else {
                    report_error("Unsupported operand types for BitAnd", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::BitOr: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value | b.int_value));
                } else {
                    report_error("Unsupported operand types for BitOr", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::BitXor: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value ^ b.int_value));
                } else {
                    report_error("Unsupported operand types for BitXor", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::BitNot: {
                Value a = POP();
                if(a.type == Value::Type::Int) {
                    PUSH(Value(~a.int_value));
                } else {
                    report_error("Unsupported operand type for BitNot", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Shl: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value << b.int_value));
                } else {
                    report_error("Unsupported operand types for Shl", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Shr: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value >> b.int_value));
                } else {
                    report_error("Unsupported operand types for Shr", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Not: {
                Value a = POP();
                PUSH(Value(!static_cast<bool>(a)));
                break;
            }
            case Opcode::Eq: {
                Value b = POP();
                Value a = POP();
                if(a == b) {
                    PUSH(Value(true));
                    break;
                }
                switch(a.type) {
                    case Value::Type::Null: {
                        PUSH(Value(b.type == Value::Type::Null));
                        break;
                    }
                    case Value::Type::Int: {
                        if(b.type == Value::Type::Int) {
                            PUSH(Value(a.int_value == b.int_value));
                        } else if(b.type == Value::Type::Float) {
                            PUSH(Value(static_cast<double>(a.int_value) == b.float_value));
                        } else {
                            PUSH(Value(false));
                        }
                        break;
                    }
                    case Value::Type::Float: {
                        if(b.type == Value::Type::Float) {
                            PUSH(Value(a.float_value == b.float_value));
                        } else if(b.type == Value::Type::Int) {
                            PUSH(Value(a.float_value == static_cast<double>(b.int_value)));
                        } else {
                            PUSH(Value(false));
                        }
                        break;
                    }
                    case Value::Type::Bool: {
                        PUSH(Value(b.type == Value::Type::Bool && a.bool_value == b.bool_value));
                        break;
                    }
                    case Value::Type::String: {
                        if(b.type == Value::Type::String) {
                            PUSH(Value(a.ptr_value == b.ptr_value));
                        } else if(b.type == Value::Type::Object && b.ptr_value->type_ == Object::Type::StrObj) {
                            PUSH(Value(a.str_value->length_ == static_cast<StrObj*>(b.ptr_value)->length_ && std::memcmp(a.str_value->data_, static_cast<StrObj*>(b.ptr_value)->data_->data(), a.str_value->length_) == 0));
                        } else {
                            PUSH(Value(false));
                        }
                        break;
                    }
                    case Value::Type::Object: {
                        Object* a_obj = a.ptr_value;
                        if(a_obj->type_ == Object::Type::Instance) {
                            Instance* a_inst = static_cast<Instance*>(a_obj);
                            auto equals_method_opt = a_inst->cls_->methods_->get(ZETA_STRING("_equals"));
                            if(!equals_method_opt.has_value()) {
                                PUSH(Value(false));
                            } else {
                                Value equals_method_val = *equals_method_opt;
                                PUSH(b);
                                CALL_METHOD_EXE(equals_method_val, a, 1);
                                Value ret = POP();
                                if (ret.type != Value::Type::Bool) {
                                    report_error(std::format("Eq: _equals method of class \"{}\" should return a boolean value", a_inst->cls_->name_->data_), Error::Type::RuntimeError);
                                    push(Value::kError);
                                    return;
                                }
                                PUSH(ret);
                            }
                        } else if(a_obj->type_ == Object::Type::UserData) {
                            PUSH(b);
                            CALL_USERDATA_METHOD(a, ZETA_STRING("_equals"), 1);
                            Value ret = POP();
                            if(ret.type == Value::Type::Bool) {
                                PUSH(ret);
                            } else {
                                report_error("Eq: UserData _equals must return a boolean value", Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                        } else if (a_obj->type_ == Object::Type::StrObj) {
                            if(b.type == Value::Type::String) {
                                PUSH(Value(static_cast<StrObj*>(a_obj)->length_ == b.str_value->length_ && std::memcmp(static_cast<StrObj*>(a_obj)->data_->data(), b.str_value->data_, b.str_value->length_) == 0));
                            } else if(b.type == Value::Type::Object && b.ptr_value->type_ == Object::Type::StrObj) {
                                PUSH(Value(static_cast<StrObj*>(a_obj)->length_ == static_cast<StrObj*>(b.ptr_value)->length_ && std::memcmp(static_cast<StrObj*>(a_obj)->data_->data(), static_cast<StrObj*>(b.ptr_value)->data_->data(), static_cast<StrObj*>(a_obj)->length_) == 0));
                            } else {
                                PUSH(Value(false));
                            }
                        } else {
                            PUSH(Value(b.type == Value::Type::Object && a.ptr_value == b.ptr_value));
                        }
                        break;
                    }
                    case Value::Type::NativeClass: {
                        PUSH(Value(false));
                        break;
                    }
                    case Value::Type::Error: {
                        PUSH(Value(b.type == Value::Type::Error));
                        break;
                    }
                    default: assert(false);
                }
                break;
            }
            case Opcode::Neq: {
                Value b = POP();
                Value a = POP();
                if(a == b) {
                    PUSH(Value(false));
                    break;
                }
                switch(a.type) {
                    case Value::Type::Null: {
                        PUSH(Value(b.type != Value::Type::Null));
                        break;
                    }
                    case Value::Type::Int: {
                        if(b.type == Value::Type::Int) {
                            PUSH(Value(a.int_value != b.int_value));
                        } else if(b.type == Value::Type::Float) {
                            PUSH(Value(static_cast<double>(a.int_value) != b.float_value));
                        } else {
                            PUSH(Value(true));
                        }
                        break;
                    }
                    case Value::Type::Float: {
                        if(b.type == Value::Type::Float) {
                            PUSH(Value(a.float_value != b.float_value));
                        } else if(b.type == Value::Type::Int) {
                            PUSH(Value(a.float_value != static_cast<double>(b.int_value)));
                        } else {
                            PUSH(Value(true));
                        }
                        break;
                    }
                    case Value::Type::Bool: {
                        PUSH(Value(!(b.type == Value::Type::Bool && a.bool_value == b.bool_value)));
                        break;
                    }
                    case Value::Type::String: {
                        if(b.type == Value::Type::String) {
                            PUSH(Value(!(a.ptr_value == b.ptr_value)));
                        } else if(b.type == Value::Type::Object && b.ptr_value->type_ == Object::Type::StrObj) {
                            PUSH(Value(!(a.str_value->length_ == static_cast<StrObj*>(b.ptr_value)->length_ && std::memcmp(a.str_value->data_, static_cast<StrObj*>(b.ptr_value)->data_->data(), a.str_value->length_) == 0)));
                        } else {
                            PUSH(Value(true));
                        }
                        break;
                    }
                    case Value::Type::Object: {
                        Object* a_obj = a.ptr_value;
                        if(a_obj->type_ == Object::Type::Instance) {
                            Instance* a_inst = static_cast<Instance*>(a_obj);
                            auto equals_method_opt = a_inst->cls_->methods_->get(ZETA_STRING("_equals"));
                            if(!equals_method_opt.has_value()) {
                                PUSH(Value(true));
                            } else {
                                Value equals_method_val = *equals_method_opt;
                                PUSH(b);
                                CALL_METHOD_EXE(equals_method_val, a, 1);
                                Value ret = POP();
                                if (ret.type != Value::Type::Bool) {
                                    report_error(std::format("Eq: _equals method of class \"{}\" should return a boolean value", a_inst->cls_->name_->data_), Error::Type::RuntimeError);
                                    push(Value::kError);
                                    return;
                                }
                                PUSH(Value(!ret.bool_value));
                            }
                        } else if(a_obj->type_ == Object::Type::UserData) {
                            PUSH(b);
                            CALL_USERDATA_METHOD(a, ZETA_STRING("_equals"), 1);
                            Value ret = POP();
                            if(ret.type == Value::Type::Bool) {
                                PUSH(Value(!ret.bool_value));
                            } else {
                                report_error("Neq: UserData _equals must return a boolean value", Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                        } else if (a_obj->type_ == Object::Type::StrObj) {
                            if(b.type == Value::Type::String) {
                                PUSH(Value(!(static_cast<StrObj*>(a_obj)->length_ == b.str_value->length_ && std::memcmp(static_cast<StrObj*>(a_obj)->data_->data(), b.str_value->data_, b.str_value->length_) == 0)));
                            } else if(b.type == Value::Type::Object && b.ptr_value->type_ == Object::Type::StrObj) {
                                PUSH(Value(!(static_cast<StrObj*>(a_obj)->length_ == static_cast<StrObj*>(b.ptr_value)->length_ && std::memcmp(static_cast<StrObj*>(a_obj)->data_->data(), static_cast<StrObj*>(b.ptr_value)->data_->data(), static_cast<StrObj*>(a_obj)->length_) == 0)));
                            } else {
                                PUSH(Value(true));
                            }
                        } else {
                            PUSH(Value(!(b.type == Value::Type::Object && a.ptr_value == b.ptr_value)));
                        }
                        break;
                    }
                    case Value::Type::NativeClass: {
                        PUSH(Value(true));
                        break;
                    }
                    case Value::Type::Error: {
                        PUSH(Value(b.type != Value::Type::Error));
                        break;
                    }
                    default: assert(false);
                }
                break;
            }
            case Opcode::Lt: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value < b.int_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Float) {
                    PUSH(Value(a.float_value < b.float_value));
                } else if(a.type == Value::Type::Int && b.type == Value::Type::Float) {
                    PUSH(Value(static_cast<double>(a.int_value) < b.float_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Int) {
                    PUSH(Value(a.float_value < static_cast<double>(b.int_value)));
                } else {
                    report_error("Unsupported operand types for Lt", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Gt: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value > b.int_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Float) {
                    PUSH(Value(a.float_value > b.float_value));
                } else if(a.type == Value::Type::Int && b.type == Value::Type::Float) {
                    PUSH(Value(static_cast<double>(a.int_value) > b.float_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Int) {
                    PUSH(Value(a.float_value > static_cast<double>(b.int_value)));
                } else {
                    report_error("Unsupported operand types for Gt", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Le: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value <= b.int_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Float) {
                    PUSH(Value(a.float_value <= b.float_value));
                } else if(a.type == Value::Type::Int && b.type == Value::Type::Float) {
                    PUSH(Value(static_cast<double>(a.int_value) <= b.float_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Int) {
                    PUSH(Value(a.float_value <= static_cast<double>(b.int_value)));
                } else {
                    report_error("Unsupported operand types for Le", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Ge: {
                Value b = POP();
                Value a = POP();
                if(a.type == Value::Type::Int && b.type == Value::Type::Int) {
                    PUSH(Value(a.int_value >= b.int_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Float) {
                    PUSH(Value(a.float_value >= b.float_value));
                } else if(a.type == Value::Type::Int && b.type == Value::Type::Float) {
                    PUSH(Value(static_cast<double>(a.int_value) >= b.float_value));
                } else if(a.type == Value::Type::Float && b.type == Value::Type::Int) {
                    PUSH(Value(a.float_value >= static_cast<double>(b.int_value)));
                } else {
                    report_error("Unsupported operand types for Ge", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Is: {
                Value b = POP();
                Value a = POP();
                PUSH(Value(a == b));
                break;
            }
            case Opcode::Jump: {
                uint32_t offset;
                READ_UINT32(offset);
                cur_frame_->ip = offset;
                break;
            }
            case Opcode::JumpIfFalse: {
                uint32_t offset;
                READ_UINT32(offset);
                Value cond = POP();
                if(!static_cast<bool>(cond)) {
                    cur_frame_->ip = offset;
                }
                break;
            }
            case Opcode::JumpIfTrue: {
                uint32_t offset;
                READ_UINT32(offset);
                Value cond = POP();
                if(static_cast<bool>(cond)) {
                    cur_frame_->ip = offset;
                }
                break;
            }
            case Opcode::Ret:{
                Value ret_val = POP();
                assert(cur_frame_->top == cur_frame_->base + cur_frame_->routine->local_count);
                pop_frame();
                PUSH(ret_val);
                if(stack_frames_.size() == init_depth - 1) {
                    return;
                }
                break;
            }
            case Opcode::Call: {
                uint8_t arg_count;
                READ_BYTE(arg_count);
                Value callee = POP();
                CALL_(callee, arg_count) 
                else if (callee.type == Value::Type::Object && callee.ptr_value->type_ == Object::Type::Class) {
                    gc_->lock();
                    Class* cls = static_cast<Class*>(callee.ptr_value);
                    Instance* instance = gc_->allocate<Instance>(gc_.get(), cls);
                    auto constructor = cls->methods_->get(ZETA_STRING("_init"));
                    if(constructor.has_value()) {
                        Value constructor_val = *constructor;
                        if (constructor_val.type == Value::Type::Function) {
                            Routine* routine = constructor_val.func_value;
                            if(arg_count != routine->arity - 1) {
                                report_error(std::format("Constructor expects {} arguments, but {} were provided", routine->arity - 1, arg_count), Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                            push_frame(routine);
                            StackFrame* prev_frame = cur_frame_ - 1;
                            cur_frame_->base[0] = Value(instance);
                            std::memcpy(cur_frame_->base + 1, prev_frame->top - arg_count, arg_count * sizeof(Value));
                            prev_frame->top -= arg_count;
                            gc_->unlock();
                        } else if (constructor_val.type == Value::Type::NativeFunc) {
                            push_native_frame(arg_count + 1);
                            cur_frame_->base[0] = Value(instance);
                            StackFrame* prev_frame = cur_frame_ - 1;
                            std::memcpy(cur_frame_->base + 1, prev_frame->top - arg_count, arg_count * sizeof(Value));
                            prev_frame->top -= arg_count;
                            gc_->unlock();
                            constructor_val.native_func_value(this, arg_count + 1);
                            Value ret_val = POP();
                            pop_frame();
                            PUSH(ret_val);
                        } else {
                            assert(false);
                            gc_->unlock();
                            report_error(std::format("Constructor of class \"{}\" is not a function", cls->name_->data_), Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                    } else {
                        PUSH(Value(instance));
                        gc_->unlock();
                    }
                } else if (callee.type == Value::Type::NativeClass) {
                    NativeClass* native_cls = callee.native_class_value;
                    UserData* ud = gc_->adopt(native_cls, cur_frame_->top - arg_count, arg_count);
                    cur_frame_->top -= arg_count;
                    if(!ud) {
                        push(Value::kError);
                        return;
                    }
                    PUSH(Value(ud));
                } 
                else {
                    report_error("Call: callee must be a function", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::GetField: {
                Value obj_val = POP();
                if(obj_val.type != Value::Type::Object) {
                    report_error("GetField: object must be a class instance or userdata", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                uint32_t name_index;
                READ_UINT32(name_index);
                assert(name_index < cur_frame_->routine->constants.size());
                Value name_val = cur_frame_->routine->constants[name_index];
                assert(name_val.type == Value::Type::String);
                String* field_name = name_val.str_value;
                if(obj_val.ptr_value->type_ == Object::Type::Instance) {
                    Instance* instance = static_cast<Instance*>(obj_val.ptr_value);
                    auto field_val_opt = instance->fields_->get(field_name);
                    if(!field_val_opt.has_value()) {
                        report_error(std::format("GetField: field \"{}\" not found in instance of class \"{}\"", field_name->data_, instance->cls_->name_->data_), Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    PUSH(field_val_opt.value());
                } else if(obj_val.ptr_value->type_ == Object::Type::UserData) {
                    UserData* ud = static_cast<UserData*>(obj_val.ptr_value);
                    ud->get_field(field_name);
                } else {
                    report_error("GetField: object must be a class instance or userdata", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::SetField: {
                Value field_val = POP();
                Value obj_val = POP();
                if(obj_val.type != Value::Type::Object) {
                    report_error("SetField: object must be a class instance or userdata", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                uint32_t name_index;
                READ_UINT32(name_index);
                assert(name_index < cur_frame_->routine->constants.size());
                Value name_val = cur_frame_->routine->constants[name_index];
                assert(name_val.type == Value::Type::String);
                String* field_name = name_val.str_value;
                if(obj_val.ptr_value->type_ == Object::Type::Instance) {
                    Instance* instance = static_cast<Instance*>(obj_val.ptr_value);
                    instance->fields_->set(field_name, field_val);
                } else if(obj_val.ptr_value->type_ == Object::Type::UserData) {
                    UserData* ud = static_cast<UserData*>(obj_val.ptr_value);
                    ud->set_field(field_name, field_val);
                } else {
                    report_error("SetField: object must be a class instance or userdata", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::CallMethod: {
                uint8_t arg_count;
                READ_BYTE(arg_count);
                Value obj_val = POP();
                uint32_t name_index;
                READ_UINT32(name_index);
                assert(name_index < cur_frame_->routine->constants.size());
                Value name_val = cur_frame_->routine->constants[name_index];
                assert(name_val.type == Value::Type::String);
                String* method_name = name_val.str_value;
                if(obj_val.type == Value::Type::String) {
                    if(method_name == ZETA_STRING("len")){
                        if(arg_count != 0) {
                            report_error(std::format("Method \"len\" expects 0 arguments, but {} were provided", arg_count), Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        PUSH(Value(static_cast<int64_t>(obj_val.str_value->length_)));
                        break;
                    } else {
                        report_error(std::format("CallMethod: string does not have method \"{}\"", method_name->data_), Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                } else if(obj_val.type == Value::Type::Object) {
                    Object* obj = obj_val.ptr_value;
                    switch(obj->type_) {
                        case Object::Type::Array: {
                            if(method_name == ZETA_STRING("size")) {
                                if(arg_count != 0) {
                                    report_error(std::format("Method \"size\" expects 0 arguments, but {} were provided", arg_count), Error::Type::RuntimeError);
                                    push(Value::kError);
                                    return;
                                }
                                Array* arr = static_cast<Array*>(obj);
                                PUSH(Value(static_cast<int64_t>(arr->size_)));
                                break;
                            } else if (method_name == ZETA_STRING("add")) {
                                GCLockGuard lock(gc_.get());
                                if(arg_count != 1) {
                                    report_error(std::format("Method \"add\" expects 1 argument, but {} were provided", arg_count), Error::Type::RuntimeError);
                                    push(Value::kError);
                                    return;
                                }
                                Array* arr = static_cast<Array*>(obj);
                                Value value_to_add = POP();
                                arr->add(value_to_add);
                                PUSH(Value::kNull);
                                break;
                            } else {
                                report_error(std::format("CallMethod: array does not have method \"{}\"", method_name->data_), Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                        }
                        case Object::Type::Map: {
                            if(method_name == ZETA_STRING("size")) {
                                if(arg_count != 0) {
                                    report_error(std::format("Method \"size\" expects 0 arguments, but {} were provided", arg_count), Error::Type::RuntimeError);
                                    push(Value::kError);
                                    return;
                                }
                                Map* map = static_cast<Map*>(obj);
                                PUSH(Value(static_cast<int64_t>(map->size_)));
                                break;
                            } else {
                                report_error(std::format("CallMethod: map does not have method \"{}\"", method_name->data_), Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                        }
                        case Object::Type::StrObj: {
                            if(method_name == ZETA_STRING("len")) {
                                if(arg_count != 0) {
                                    report_error(std::format("Method \"len\" expects 0 arguments, but {} were provided", arg_count), Error::Type::RuntimeError);
                                    push(Value::kError);
                                    return;
                                }
                                StrObj* str_obj = static_cast<StrObj*>(obj);
                                PUSH(Value(static_cast<int64_t>(str_obj->length_)));
                                break;
                            } else {
                                report_error(std::format("CallMethod: string object does not have method \"{}\"", method_name->data_), Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                        }
                        case Object::Type::Instance: {
                            Instance* instance = static_cast<Instance*>(obj_val.ptr_value);
                            Class* cls = instance->cls_;
                            std::optional<Value> method_val_opt;
                            while(cls) {
                                method_val_opt = cls->methods_->get(method_name);
                                if(method_val_opt.has_value()) {
                                    break;
                                }
                                cls = cls->base_;
                            }
                            if(!method_val_opt.has_value()) {
                                report_error(std::format("CallMethod: method \"{}\" not found in class \"{}\" or its superclasses", method_name->data_, instance->cls_->name_->data_), Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                            Value method_val = *method_val_opt;
                            CALL_METHOD(method_val, obj_val, arg_count);
                            break;
                        }
                        case Object::Type::Class: {
                            Class* cls = static_cast<Class*>(obj_val.ptr_value);
                            auto method_val_opt = cls->methods_->get(method_name);
                            if(!method_val_opt.has_value()) {
                                report_error(std::format("CallMethod: method \"{}\" not found in class \"{}\"", method_name->data_, static_cast<Class*>(obj_val.ptr_value)->name_->data_), Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                            Value method_val = *method_val_opt;
                            CALL_FUNC(method_val, arg_count);
                            break;
                        }
                        case Object::Type::UserData: {
                            UserData* ud = static_cast<UserData*>(obj);
                            push_native_frame(arg_count + 1);
                            cur_frame_->base[0] = obj_val;
                            StackFrame* prev_frame = cur_frame_ - 1;
                            std::memcpy(cur_frame_->base + 1, prev_frame->top - arg_count, arg_count * sizeof(Value));
                            prev_frame->top -= arg_count;
                            ud->call_method(method_name, arg_count);
                            Value ret_val = pop();
                            pop_frame();
                            push(ret_val);
                            break;
                        }
                        default: {
                            report_error("CallMethod: object must be an array, map, string, class instance or userdata", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                    }
                }
                break;
            }
            case Opcode::SuperCall: {
                uint8_t arg_count;
                READ_BYTE(arg_count);
                Value obj_val = POP();
                uint32_t name_index;
                READ_UINT32(name_index);
                assert(name_index < cur_frame_->routine->constants.size());
                Value name_val = cur_frame_->routine->constants[name_index];
                assert(name_val.type == Value::Type::String);
                String* method_name = name_val.str_value;
                assert(obj_val.type == Value::Type::Object && obj_val.ptr_value->type_ == Object::Type::Instance);
                Instance* instance = static_cast<Instance*>(obj_val.ptr_value);
                Class* super_class;
                if(cur_frame_->routine->owner_class) {
                    super_class = cur_frame_->routine->owner_class->base_;
                } else {
                    assert(false);
                }
                std::optional<Value> method_val_opt;
                while(super_class) {
                    method_val_opt = super_class->methods_->get(method_name);
                    if(method_val_opt.has_value()) {
                        break;
                    }
                    super_class = super_class->base_;
                }
                if(!method_val_opt.has_value()) {
                    report_error(std::format("SuperCall: method \"{}\" not found in superclass of class \"{}\"", method_name->data_, instance->cls_->name_->data_), Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                Value method_val = *method_val_opt;
                CALL_METHOD(method_val, obj_val, arg_count);
                break;
            }
            case Opcode::IndexGet: {
                Value index = POP();
                Value obj_val = POP();
                if(obj_val.type != Value::Type::Object) {
                    report_error("IndexGet: object must be an array or map", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                if(obj_val.ptr_value->type_ == Object::Type::Array) {
                    Array* arr = static_cast<Array*>(obj_val.ptr_value);
                    if(index.type != Value::Type::Int) {
                        report_error("IndexGet: array index must be an integer", Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    int64_t idx = index.int_value;
                    if(idx < 0 || idx >= arr->size_) {
                        report_error("IndexGet: array index out of bounds", Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    PUSH(arr->get(idx));
                } else if(obj_val.ptr_value->type_ == Object::Type::Map) {
                    Map* map = static_cast<Map*>(obj_val.ptr_value);
                    String* key;
                    if(index.type == Value::Type::String) {
                        key = index.str_value;
                    } else if(index.type == Value::Type::Object && index.ptr_value->type_ == Object::Type::StrObj) {
                        key = intern_string(static_cast<StrObj*>(index.ptr_value));
                    } else {
                        report_error("IndexGet: map key must be a string", Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    auto val_opt = map->get(key);
                    if(!val_opt.has_value()) {
                        report_error(std::format("IndexGet: key \"{}\" not found in map", key->data_), Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    PUSH(val_opt.value());
                } else {
                    report_error("IndexGet: object must be an array or map", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::IndexSet: {
                GCLockGuard lock(gc_.get());
                Value value = POP();
                Value index = POP();
                Value obj_val = POP();
                if(obj_val.type != Value::Type::Object) {
                    report_error("IndexSet: object must be an array or map", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                if(obj_val.ptr_value->type_ == Object::Type::Array) {
                    Array* arr = static_cast<Array*>(obj_val.ptr_value);
                    if(index.type != Value::Type::Int) {
                        report_error("IndexSet: array index must be an integer", Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    int64_t idx = index.int_value;
                    if(idx < 0 || idx >= arr->size_) {
                        report_error("IndexSet: array index out of bounds", Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    arr->set(idx, value);
                } else if(obj_val.ptr_value->type_ == Object::Type::Map) {
                    Map* map = static_cast<Map*>(obj_val.ptr_value);
                    String* key;
                    if(index.type == Value::Type::String) {
                        key = index.str_value;
                    } else if(index.type == Value::Type::Object && index.ptr_value->type_ == Object::Type::StrObj) {
                        key = intern_string(static_cast<StrObj*>(index.ptr_value));
                    } else {
                        report_error("IndexSet: map key must be a string", Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                    map->set(key, value);
                } else {
                    report_error("IndexSet: object must be an array or map", Error::Type::RuntimeError);
                    push(Value::kError);
                    return;
                }
                break;
            }
            case Opcode::Pop: {
                POP();
                break;
            }
            case Opcode::Dup: {
                PUSH(*(cur_frame_->top - 1));
                break;
            }
            // TODO: 内置函数内部错误有些是可恢复的, 应该返回错误码而不是报运行时错误. 有些使用断言的地方应改成运行时错误.
            case Opcode::CallBuiltin: {
                uint8_t builtin_id;
                READ_BYTE(builtin_id);
                switch(static_cast<Builtin>(builtin_id)) {
                    case Builtin::GetIter: {
                        Value obj_val = POP();
                        if(obj_val.type != Value::Type::Object) {
                            report_error("GetIter: object must be an array, map or class instance", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        if(obj_val.ptr_value->type_ == Object::Type::Array) {
                            Iterator* iter = gc_->allocate<Iterator>(gc_.get(), static_cast<Array*>(obj_val.ptr_value));
                            PUSH(Value(iter));
                        } else if(obj_val.ptr_value->type_ == Object::Type::Map) {
                            Iterator* iter = gc_->allocate<Iterator>(gc_.get(), static_cast<Map*>(obj_val.ptr_value));
                            PUSH(Value(iter));
                        } else if (obj_val.ptr_value->type_ == Object::Type::Instance) {
                            Instance* instance = static_cast<Instance*>(obj_val.ptr_value);
                            auto iter_method_opt = instance->cls_->methods_->get(ZETA_STRING("_iter"));
                            if(!iter_method_opt.has_value()) {
                                report_error(std::format("GetIter: class \"{}\" does not have an _iter method with 0 arguments", instance->cls_->name_->data_), Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                            Value iter_method_val = *iter_method_opt;
                            CALL_METHOD(iter_method_val, obj_val, 0);
                        } else if (obj_val.ptr_value->type_ == Object::Type::UserData) {
                            CALL_USERDATA_METHOD(obj_val, ZETA_STRING("_iter"), 0);
                        } else {
                            report_error("GetIter: object must be an array, map, class instance or userdata", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        break;
                    }
                    case Builtin::IterNext: {
                        Value iter_val = POP();
                        if(iter_val.type != Value::Type::Object) {
                            report_error("IterNext: object must be an iterator or class instance", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        if(iter_val.ptr_value->type_ == Object::Type::Iterator) {
                            Iterator* iter = static_cast<Iterator*>(iter_val.ptr_value);
                            Value next_val = iter->next();
                            PUSH(next_val);
                        } else if (iter_val.ptr_value->type_ == Object::Type::Instance) {
                            Instance* instance = static_cast<Instance*>(iter_val.ptr_value);
                            auto next_method_opt = instance->cls_->methods_->get(ZETA_STRING("_next"));
                            if(!next_method_opt.has_value()) {
                                report_error(std::format("IterNext: class \"{}\" does not have a _next method with 0 arguments", instance->cls_->name_->data_), Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                            Value next_method_val = *next_method_opt;
                            CALL_METHOD(next_method_val, iter_val, 0);
                        } else if (iter_val.ptr_value->type_ == Object::Type::UserData) {
                            CALL_USERDATA_METHOD(iter_val, ZETA_STRING("_next"), 0);
                        } else {
                            report_error("IterNext: object must be an iterator, class instance or userdata", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        break;
                    }
                    case Builtin::NewArray: {
                        Value size_val = POP();
                        assert(size_val.type == Value::Type::Int);
                        int64_t size = size_val.int_value;
                        assert(size >= 0);
                        Array* arr = gc_->allocate<Array>(gc_.get(), static_cast<uint32_t>(size));
                        PUSH(Value(arr));
                        break;
                    }
                    case Builtin::NewMap: {
                        Value size_val = POP();
                        assert(size_val.type == Value::Type::Int);
                        int64_t size = size_val.int_value;
                        assert(size >= 0);
                        Map* map = gc_->allocate<Map>(gc_.get(), static_cast<uint32_t>(size));
                        PUSH(Value(map));
                        break;
                    }
                    case Builtin::Print: {
                        Value val = POP();
                        PUSH(Value::kNull); // print does not return a value, so we push null to maintain stack balance
                        switch(val.type) {
                            case Value::Type::Null: std::cout << "null"; break;
                            case Value::Type::Bool: std::cout << (val.bool_value ? "true" : "false"); break;
                            case Value::Type::Int: std::cout << val.int_value; break;
                            case Value::Type::Float: std::cout << val.float_value; break;
                            case Value::Type::String: std::cout << val.str_value->data_; break;
                            case Value::Type::Function: std::cout << "<function>"; break;
                            case Value::Type::Object: {
                                switch(val.ptr_value->type_) {
                                    case Object::Type::Array: std::cout << "<array>"; break;
                                    case Object::Type::Map: std::cout << "<map>"; break;
                                    case Object::Type::Class: std::cout << "<class>"; break;
                                    case Object::Type::Instance: std::cout << "<instance>"; break;
                                    case Object::Type::Iterator: std::cout << "<iterator>"; break;
                                    case Object::Type::StrObj: {
                                        StrObj* str_obj = static_cast<StrObj*>(val.ptr_value);
                                        std::cout << (const char*)str_obj->data_->data();
                                        break;
                                    }
                                    case Object::Type::UserData: std::cout << "<userdata>"; break;
                                    default: assert(false); break;
                                }
                                break;
                            }
                            case Value::Type::NativeClass: std::cout << "<nativeclass>"; break;
                            case Value::Type::Error: std::cout << "<error>"; break;
                            default: assert(false); break;
                        }
                        break;
                    }
                    case Builtin::Println: {
                        Value val = POP();
                        PUSH(Value::kNull); // println does not return a value, so we push null to maintain stack balance
                        switch(val.type) { //TODO: 这些字符串要改
                            case Value::Type::Null: std::cout << "null"; break;
                            case Value::Type::Bool: std::cout << (val.bool_value ? "true" : "false"); break;
                            case Value::Type::Int: std::cout << val.int_value; break;
                            case Value::Type::Float: std::cout << val.float_value; break;
                            case Value::Type::String: std::cout << val.str_value->data_; break;
                            case Value::Type::Function: std::cout << "<function>"; break;
                            case Value::Type::Object: {
                                switch(val.ptr_value->type_) {
                                    case Object::Type::Array: std::cout << "<array>"; break;
                                    case Object::Type::Map: std::cout << "<map>"; break;
                                    case Object::Type::Class: std::cout << "<class>"; break;
                                    case Object::Type::Instance: std::cout << "<instance>"; break;
                                    case Object::Type::Iterator: std::cout << "<iterator>"; break;
                                    case Object::Type::StrObj: {
                                        StrObj* str_obj = static_cast<StrObj*>(val.ptr_value);
                                        std::cout << (const char*)str_obj->data_->data();
                                        break;
                                    }
                                    case Object::Type::UserData: std::cout << "<userdata>"; break;
                                    default: assert(false); break;
                                }
                                break;
                            }
                            case Value::Type::NativeClass: std::cout << "<nativeclass>"; break;
                            case Value::Type::Error: std::cout << "<error>"; break;
                            default: assert(false); break;
                        }
                        std::cout << "\n";
                        break;
                    }
                    case Builtin::Input: {
                        std::string input;
                        std::cin >> input;
                        StrObj* str = gc_->allocate<StrObj>(gc_.get(), input.c_str(), input.size());
                        PUSH(Value(str));
                        break;
                    }
                    case Builtin::Error: {
                        Value code = POP(); 
                        assert(code.type == Value::Type::Int);
                        PUSH(Value(Value::Type::Error, code.int_value));
                        break;
                    }
                    case Builtin::Check: {
                        Value val = POP();
                        PUSH(Value(val.type != Value::Type::Error));
                        break;
                    }
                    case Builtin::Intern: {
                        Value str_val = POP();
                        if(str_val.type == Value::Type::String) {
                            PUSH(str_val);
                            break;
                        }
                        if(!(str_val.type == Value::Type::Object && str_val.ptr_value->type_ == Object::Type::StrObj)) {
                            report_error("Intern: argument must be a StrObj", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        String* interned_str = intern_string(static_cast<StrObj*>(str_val.ptr_value));
                        PUSH(Value(interned_str));
                        break;
                    }
                    case Builtin::Type: {
                        Value val = POP();
                        switch(val.type) {
                            case Value::Type::Null: PUSH(Value(ZETA_STRING("Null"))); break;
                            case Value::Type::Bool: PUSH(Value(ZETA_STRING("Bool"))); break;
                            case Value::Type::Int: PUSH(Value(ZETA_STRING("Int"))); break;
                            case Value::Type::Float: PUSH(Value(ZETA_STRING("Float"))); break;
                            case Value::Type::String: PUSH(Value(ZETA_STRING("String"))); break;
                            case Value::Type::Function: PUSH(Value(ZETA_STRING("Function"))); break;
                            case Value::Type::Object: {
                                switch(val.ptr_value->type_) {
                                    case Object::Type::Array: PUSH(Value(ZETA_STRING("Array"))); break;
                                    case Object::Type::Map: PUSH(Value(ZETA_STRING("Map"))); break;
                                    case Object::Type::Class: PUSH(Value(ZETA_STRING("Class"))); break;
                                    case Object::Type::Instance: PUSH(Value(ZETA_STRING("Instance"))); break;
                                    case Object::Type::Iterator: PUSH(Value(ZETA_STRING("Iterator"))); break;
                                    case Object::Type::StrObj: PUSH(Value(ZETA_STRING("StrObj"))); break;
                                    case Object::Type::UserData: PUSH(Value(ZETA_STRING("UserData"))); break;
                                    default: assert(false); break;
                                }
                                break;
                            }
                            case Value::Type::NativeClass: PUSH(Value(ZETA_STRING("NativeClass"))); break;
                            case Value::Type::Error: PUSH(Value(ZETA_STRING("Error"))); break;
                            default: assert(false); break;
                        }
                        break;
                    }
                    case Builtin::Int: {
                        Value val = POP();
                        if(val.type == Value::Type::Int) {
                            PUSH(val);
                        } else if(val.type == Value::Type::Float) {
                            PUSH(Value(static_cast<int64_t>(val.float_value)));
                        } else if(val.type == Value::Type::Bool) {
                            PUSH(Value(static_cast<int64_t>(val.bool_value ? 1 : 0)));
                        } else if(val.type == Value::Type::String || (val.type == Value::Type::Object && val.ptr_value->type_ == Object::Type::StrObj)) {
                            try {
                                PUSH(Value(static_cast<int64_t>(std::stoll(std::string(*val.as<std::string_view>())))));
                            } catch(const std::exception&) {
                                report_error("Int: invalid string format", Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                        } else {
                            report_error("Int: unexpected type", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        break;
                    }
                    case Builtin::Float: {
                        Value val = POP();
                        if(val.type == Value::Type::Float) {
                            PUSH(val);
                        } else if(val.type == Value::Type::Int) {
                            PUSH(Value(static_cast<double>(val.int_value)));
                        } else if(val.type == Value::Type::Bool) {
                            PUSH(Value(static_cast<double>(val.bool_value ? 1 : 0)));
                        } else if(val.type == Value::Type::String || (val.type == Value::Type::Object && val.ptr_value->type_ == Object::Type::StrObj)) {
                            try {
                                PUSH(Value(std::stod(std::string(*val.as<std::string_view>()))));
                            } catch(const std::exception&) {
                                report_error("Float: invalid string format", Error::Type::RuntimeError);
                                push(Value::kError);
                                return;
                            }
                        } else {
                            report_error("Float: unexpected type", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        break;
                    }
                    case Builtin::Str: {
                        Value val = POP();
                        if(val.type == Value::Type::Int) {
                            std::string str = std::to_string(val.int_value);
                            StrObj* str_obj = gc_->allocate<StrObj>(gc_.get(), str.c_str(), str.size());
                            PUSH(Value(str_obj));
                        } else if(val.type == Value::Type::Float) {
                            std::string str = std::to_string(val.float_value);
                            StrObj* str_obj = gc_->allocate<StrObj>(gc_.get(), str.c_str(), str.size());
                            PUSH(Value(str_obj));
                        } else if(val.type == Value::Type::Bool) {
                            PUSH(Value(val.bool_value ? ZETA_STRING("true") : ZETA_STRING("false")));
                        } else if(val.type == Value::Type::Null) {
                            PUSH(Value(ZETA_STRING("null")));
                        } else {
                            report_error("Str: unexpected type", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        break;
                    }
                    case Builtin::Assert: {
                        Value condition = POP();
                        if(condition.type != Value::Type::Bool) {
                            report_error("Assert: condition must be a boolean", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        if(!condition.bool_value) {
                            report_error("Assertion failed", Error::Type::RuntimeError);
                            push(Value::kError);
                            return;
                        }
                        PUSH(Value::kNull); 
                        break;
                    }
                    default: {
                        report_error(std::format("Unknown builtin function: {:#04x}", builtin_id), Error::Type::RuntimeError);
                        push(Value::kError);
                        return;
                    }
                }
                break;
            }
            case Opcode::Halt: {
                report_error("Program halted", Error::Type::RuntimeError);
                push(Value::kError);
                return;
            }
            default: {
                report_error(std::format("Unknown opcode: {:#04x}", static_cast<int>(opcode)), Error::Type::RuntimeError);
                push(Value::kError);
                return;
            }
        }
    }
}

String* VM::intern_string(const std::string& str) {
    return string_table_.intern(str);
}

String* VM::intern_string(StrObj* str_obj) {
    std::string str(static_cast<char*>(str_obj->data_->data()), str_obj->length_);
    return intern_string(str);
}

void VM::push_frame(Routine* routine) {
    StackFrame frame;
    frame.routine = routine;
    frame.base = stack_.top;
    frame.top = frame.base + routine->local_count;
    frame.ip = 0;
    stack_frames_.push_back(frame);
    stack_.top += routine->local_count + routine->max_stack_size;
    if(stack_.top > stack_.base + stack_.capacity) {
        report_error("Stack overflow", Error::Type::RuntimeError);
        throw VMException(VMException::Type::StackOverflow);
    }
    // Initialize local variables to null, avoid garbage values
    std::memset(frame.base, 0, sizeof(Value) * frame.routine->local_count);
    cur_frame_ = &stack_frames_.back();
}

void VM::push_native_frame(uint32_t local_count) {
    StackFrame frame;
    frame.routine = nullptr;
    frame.base = stack_.top;
    frame.top = frame.base + local_count;
    frame.ip = -1;
    stack_frames_.push_back(frame);
    stack_.top += local_count;
    if(stack_.top > stack_.base + stack_.capacity) {
        report_error("Stack overflow", Error::Type::RuntimeError);
        throw VMException(VMException::Type::StackOverflow);
    }
    // Initialize local variables to null, avoid garbage values
    std::memset(frame.base, 0, sizeof(Value) * local_count);
    cur_frame_ = &stack_frames_.back();
}

void VM::pop_frame() {
    stack_.top = stack_frames_.back().base;
    stack_frames_.pop_back();
    cur_frame_ = &stack_frames_.back();
}

}
