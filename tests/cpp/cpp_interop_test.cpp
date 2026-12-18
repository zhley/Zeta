#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest/doctest.h"

#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <vector>

#include "zeta/vm/vm.h"
#include "zeta/compiler/compiler.h"
#include "zeta/compiler/bytecode.h"

namespace {

void error_handler(Zeta::VM::Error error) {
    if (error.is_vm_error()) {
        FAIL(std::format("Unexpected error [VM][{} Error]: {}\n", Zeta::VM::Error::type_name(error.type), error.message));
    } else {
        FAIL(std::format("Unexpected error [RT][{} Error][line {} in {}]: {}\n", Zeta::VM::Error::type_name(error.type), error.line, error.module_name, error.message));
    }
}

std::string script_path(const std::string& file) {
    return std::string(CPP_TEST_DIR) + "/" + file;
}

std::unique_ptr<Zeta::Module> load_script(Zeta::VM& vm, const std::string& file) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = Zeta::compile_module(script_path(file), &error);
    if (!module) {
        FAIL_CHECK("compile " << file << ": " << error);
        return nullptr;
    }
    vm.load_module(module.get());
    return module;
}

// Calls the module's main() (0 arguments) and pops its return value.
void call_main(Zeta::VM& vm, const Zeta::Module& module) {
    int main_idx = vm.find_global(module.name, "main");
    vm.push(vm.get_global(main_idx));
    vm.call(0);
    vm.pop();
}

void native_add(Zeta::VM* vm, int argc) {
    Zeta::Value a = vm->get_local(0);
    Zeta::Value b = vm->get_local(1);
    vm->push(Zeta::Value(a.int_v + b.int_v));
}

void native_expect_eq(Zeta::VM* vm, int argc) {
    Zeta::Value a = vm->get_local(0);
    Zeta::Value b = vm->get_local(1);
    CHECK(a == b);
    vm->push(Zeta::Value());
}

// Attached to a Zeta class, so argc includes `this` at local 0.
void native_mul(Zeta::VM* vm, int argc) {
    CHECK(argc == 3);
    Zeta::Value a = vm->get_local(1);
    Zeta::Value b = vm->get_local(2);
    CHECK(a.type == Zeta::Value::Type::Int);
    CHECK(b.type == Zeta::Value::Type::Int);
    vm->push(Zeta::Value(a.int_v * b.int_v));
}

struct HostPoint {
    int64_t x = 1;
    int64_t y = 2;
    int64_t iter_pos = 0; // iterator cursor for _iter/_next
};

class HostPointType : public Zeta::NativeClass {
public:
    explicit HostPointType(Zeta::VM* vm) : Zeta::NativeClass("NativePoint", vm) {
        name_x_ = vm->intern_string("x");
        name_y_ = vm->intern_string("y");
        name_get_x_ = vm->intern_string("get_x");
        name_get_y_ = vm->intern_string("get_y");
        name_set_x_ = vm->intern_string("set_x");
        name_sum_ = vm->intern_string("sum");
        name_equals_ = vm->intern_string("_equals");
        name_iter_ = vm->intern_string("_iter");
        name_next_ = vm->intern_string("_next");
    }

    // Called by the VM for `NativePoint()` / `NativePoint(x, y)`.
    // Must not call any VM API.
    void* create(const Zeta::Value* args, int argc) override {
        auto* p = new HostPoint();
        if (argc >= 2) {
            if (args[0].type == Zeta::Value::Type::Int) p->x = args[0].int_v;
            if (args[1].type == Zeta::Value::Type::Int) p->y = args[1].int_v;
        }
        ++created;
        return p;
    }

    void destroy(void* instance) noexcept override {
        ++destroyed;
        delete static_cast<HostPoint*>(instance);
    }

    void get_field(void* instance, Zeta::String* field_name) override {
        auto* p = static_cast<HostPoint*>(instance);
        if (field_name == name_x_) {
            vm_->push(Zeta::Value(p->x));
        } else if (field_name == name_y_) {
            vm_->push(Zeta::Value(p->y));
        } else {
            throw Zeta::RuntimeException(Zeta::VM::Error::Type::Name, "HostPoint.get_field: unknown field");
        }
    }

    void set_field(void* instance, Zeta::String* field_name, const Zeta::Value& value) override {
        auto* p = static_cast<HostPoint*>(instance);
        if (value.type != Zeta::Value::Type::Int) {
            throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint.set_field: value must be Int");
        }
        if (field_name == name_x_) {
            p->x = value.int_v;
        } else if (field_name == name_y_) {
            p->y = value.int_v;
        } else {
            throw Zeta::RuntimeException(Zeta::VM::Error::Type::Name, "HostPoint.set_field: unknown field");
        }
    }

    void call_method(void* instance, Zeta::String* method_name, int argc) override {
        auto* p = static_cast<HostPoint*>(instance);
        if (method_name == name_get_x_) {
            if (argc != 0) {
                throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint.get_x: argc must be 0");
            }
            vm_->push(Zeta::Value(p->x));
        } else if (method_name == name_get_y_) {
            if (argc != 0) {
                throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint.get_y: argc must be 0");
            }
            vm_->push(Zeta::Value(p->y));
        } else if (method_name == name_set_x_) {
            if (argc != 1) {
                throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint.set_x: argc must be 1 (v, excluding this)");
            }
            Zeta::Value v = vm_->get_local(1);
            if (v.type != Zeta::Value::Type::Int) {
                throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint.set_x: v must be Int");
            }
            p->x = v.int_v;
            vm_->push(Zeta::Value::kNull);
        } else if (method_name == name_sum_) {
            if (argc != 0) {
                throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint.sum: argc must be 0");
            }
            vm_->push(Zeta::Value(p->x + p->y));
        } else if (method_name == name_equals_) {
            // _equals(other) -> Bool; used by == / !=
            if (argc != 1) {
                throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint._equals: argc must be 1 (other, excluding this)");
            }
            Zeta::Value other = vm_->get_local(1);
            bool eq = false;
            if (other.type == Zeta::Value::Type::UserData) {
                auto* oud = other.user_data_v;
                if (oud->native_class() == this) {
                    auto* op = static_cast<HostPoint*>(oud->data());
                    eq = (p->x == op->x && p->y == op->y);
                }
            }
            vm_->push(Zeta::Value(eq));
        } else if (method_name == name_iter_) {
            // _iter() -> this (iterates x then y)
            if (argc != 0) {
                throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint._iter: argc must be 0");
            }
            p->iter_pos = 0;
            vm_->push(vm_->get_local(0));
        } else if (method_name == name_next_) {
            // _next() -> Int or Error when exhausted
            if (argc != 0) {
                throw Zeta::RuntimeException(Zeta::VM::Error::Type::Type, "HostPoint._next: argc must be 0");
            }
            if (p->iter_pos == 0) {
                p->iter_pos = 1;
                vm_->push(Zeta::Value(p->x));
            } else if (p->iter_pos == 1) {
                p->iter_pos = 2;
                vm_->push(Zeta::Value(p->y));
            } else {
                vm_->push(Zeta::Value::make_error(vm_->intern_string("End")));
            }
        } else {
            throw Zeta::RuntimeException(Zeta::VM::Error::Type::Name, "HostPoint: unknown method");
        }
    }

    int created = 0;
    int destroyed = 0;

private:
    Zeta::String* name_x_ = nullptr;
    Zeta::String* name_y_ = nullptr;
    Zeta::String* name_get_x_ = nullptr;
    Zeta::String* name_get_y_ = nullptr;
    Zeta::String* name_set_x_ = nullptr;
    Zeta::String* name_sum_ = nullptr;
    Zeta::String* name_equals_ = nullptr;
    Zeta::String* name_iter_ = nullptr;
    Zeta::String* name_next_ = nullptr;
};

int g_native_point_index = -1;
std::vector<std::unique_ptr<HostPoint>> g_host_points;

void native_make_point(Zeta::VM* vm, int argc) {
    auto pt = std::make_unique<HostPoint>();
    HostPoint* raw = pt.get();
    g_host_points.push_back(std::move(pt));
    if (g_native_point_index < 0) {
        throw Zeta::RuntimeException(Zeta::VM::Error::Type::Name, "make_point: NativePoint not registered");
    }
    vm->push(vm->get_global(g_native_point_index));
    vm->borrow_user_data(raw);
}

// Allocates large objects (> ZETA_GC_BIG_OBJECT) directly in the old
// generation to force full GCs. Adopted UserData host data is reclaimed only
// on full GC, so tests need to actually trigger it.
void churn_old_generation(Zeta::VM& vm, int rounds = 5000) {
    std::string big(1024, 'x');
    for (int i = 0; i < rounds; ++i) {
        vm.new_str_obj(big);
        vm.pop();
    }
}

} // namespace

// ---- test cases ----

TEST_CASE("stack operations") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    vm.push(Zeta::Value(int64_t(10)));
    vm.push(Zeta::Value(int64_t(20)));
    vm.push(Zeta::Value(int64_t(30)));
    vm.push(Zeta::Value(int64_t(40)));
    vm.push(Zeta::Value(int64_t(50)));

    CHECK(vm.peek(-1)->int_v == 50);
    CHECK(vm.peek(-2)->int_v == 40);
    CHECK(vm.peek(-3)->int_v == 30);

    CHECK(vm.get_local(0).int_v == 10);
    CHECK(vm.get_local(1).int_v == 20);
    CHECK(vm.get_local(2).int_v == 30);

    vm.set_local(3, Zeta::Value(int64_t(80)));
    CHECK(vm.get_local(3).int_v == 80);
    vm.set_local(4, Zeta::Value(int64_t(90)));
    CHECK(vm.get_local(4).int_v == 90);

    CHECK(vm.pop().int_v == 90);

    vm.pop(2);
    CHECK(vm.peek(-1)->int_v == 20);

    Zeta::Value* slot = vm.push(Zeta::Value(int64_t(5)));
    CHECK(vm.peek(-1)->int_v == 5);
    *slot = Zeta::Value(int64_t(7));
    CHECK(vm.peek(-1)->int_v == 7);
    vm.pop(3);
}

TEST_CASE("intern string") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    Zeta::String* a = vm.intern_string("abc");
    Zeta::String* b = vm.intern_string("abc");
    CHECK(a == b);
    CHECK(std::string(a->data(), a->length()) == "abc");

    vm.new_str_obj("abc");
    Zeta::Value str_obj_val = vm.pop();
    auto* str_obj = str_obj_val.str_obj_v;
    Zeta::String* c = vm.intern_string(str_obj);
    CHECK(c == a);
}

TEST_CASE("new array / map / string objects") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    vm.new_array();
    Zeta::Value arr = vm.pop();
    CHECK(arr.type == Zeta::Value::Type::Array);
    CHECK(arr.array_v->size() == 0);

    vm.new_array(5);
    Zeta::Value arr5 = vm.pop();
    CHECK(arr5.type == Zeta::Value::Type::Array);
    CHECK(arr5.array_v->size() == 5);

    vm.new_map();
    Zeta::Value map = vm.pop();
    CHECK(map.type == Zeta::Value::Type::Map);

    vm.new_str_obj("hello");
    Zeta::Value str = vm.pop();
    CHECK(str.type == Zeta::Value::Type::StrObj);
    auto* str_obj = str.str_obj_v;
    CHECK(std::string(str_obj->data(), str_obj->length()) == "hello");
}

TEST_CASE("register function called from C++") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    int idx = vm.register_native_function("add", native_add);
    CHECK(idx >= 0);
    CHECK(vm.find_global("", "add") == idx);

    Zeta::Value fn = vm.get_global(idx);
    CHECK(fn.type == Zeta::Value::Type::NativeFunc);

    vm.push(Zeta::Value(int64_t(2)));
    vm.push(Zeta::Value(int64_t(3)));
    vm.push(fn);
    vm.call(2);
    Zeta::Value result = vm.pop();
    CHECK(result.type == Zeta::Value::Type::Int);
    CHECK(result.int_v == 5);
}

TEST_CASE("register native class called from C++") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* type_ptr = type.get();
    int idx = vm.register_native_class(std::move(type));
    CHECK(idx >= 0);
    CHECK(vm.find_global("", "NativePoint") == idx);

    Zeta::Value cls = vm.get_global(idx);
    CHECK(cls.type == Zeta::Value::Type::NativeClass);
    CHECK(static_cast<bool>(cls));

    // No-arg construction uses the defaults from create().
    vm.push(cls);
    vm.new_instance(0);
    Zeta::Value ud_val = vm.pop();
    CHECK(ud_val.type == Zeta::Value::Type::UserData);
    auto* ud = ud_val.user_data_v;
    CHECK(ud->is_adopted());
    CHECK(ud->native_class() == type_ptr);
    CHECK(static_cast<HostPoint*>(ud->data())->x == 1);
    CHECK(static_cast<HostPoint*>(ud->data())->y == 2);

    vm.push(ud_val);
    vm.call_method("get_x", 0);
    Zeta::Value x = vm.pop();
    CHECK(x.type == Zeta::Value::Type::Int);
    CHECK(x.int_v == 1);

    vm.push(Zeta::Value(int64_t(5)));
    vm.push(Zeta::Value(int64_t(6)));
    vm.push(cls);
    vm.new_instance(2);
    Zeta::Value ud2_val = vm.pop();
    auto* ud2 = ud2_val.user_data_v;
    CHECK(static_cast<HostPoint*>(ud2->data())->x == 5);
    CHECK(static_cast<HostPoint*>(ud2->data())->y == 6);
}

TEST_CASE("register native method") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);
    vm.register_native_function("expect_eq", native_expect_eq);

    auto module = load_script(vm, "zeta_class.zt");
    if (!module) return;

    int cls_idx = vm.find_global(module->name, "Calc");
    CHECK(cls_idx >= 0);

    // register_native_method pops the class from the stack top.
    vm.push(vm.get_global(cls_idx));
    vm.register_native_method("mul", native_mul);

    call_main(vm, *module);

    vm.push(Zeta::Value(int64_t(9)));
    vm.push(Zeta::Value(int64_t(4)));
    vm.push(vm.get_global(cls_idx));
    vm.new_instance(0);
    vm.call_method("mul", 2);
    Zeta::Value result = vm.pop();
    CHECK(result.type == Zeta::Value::Type::Int);
    CHECK(result.int_v == 36);
}

TEST_CASE("borrowed UserData from C++") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* type_ptr = type.get();
    int idx = vm.register_native_class(std::move(type));
    HostPoint pt{3, 4};

    vm.push(vm.get_global(idx));
    vm.borrow_user_data(&pt);
    Zeta::Value ud_val = vm.pop();
    CHECK(ud_val.type == Zeta::Value::Type::UserData);
    CHECK(static_cast<bool>(ud_val));

    auto ud_opt = ud_val.as<Zeta::UserData*>();
    CHECK(ud_opt.has_value());
    if (ud_opt) {
        CHECK((*ud_opt)->data() == &pt);
        CHECK((*ud_opt)->native_class() == type_ptr);
        CHECK(!(*ud_opt)->is_adopted());

        // Field get via UserData wrapper pushes the result on the current stack.
        (*ud_opt)->get_field(vm.intern_string("x"));
        Zeta::Value x = vm.pop();
        CHECK(x.type == Zeta::Value::Type::Int);
        CHECK(x.int_v == 3);

        (*ud_opt)->set_field(vm.intern_string("x"), Zeta::Value(int64_t(30)));
        CHECK(pt.x == 30);
        (*ud_opt)->get_field(vm.intern_string("x"));
        x = vm.pop();
        CHECK(x.int_v == 30);
    }

    vm.push(ud_val);
    vm.call_method("get_y", 0);
    Zeta::Value y = vm.pop();
    CHECK(y.type == Zeta::Value::Type::Int);
    CHECK(y.int_v == 4);

    vm.push(ud_val);
    vm.call_method("sum", 0);
    Zeta::Value sum = vm.pop();
    CHECK(sum.type == Zeta::Value::Type::Int);
    CHECK(sum.int_v == 34);

    vm.push(Zeta::Value(int64_t(99)));
    vm.push(ud_val);
    vm.call_method("set_x", 1);
    vm.pop();
    CHECK(pt.x == 99);

    // The host owns `pt`: bracket the checks with a full GC.
    churn_old_generation(vm, 1000);
    CHECK(type_ptr->destroyed == 0);
}

TEST_CASE("adopted UserData GC lifetime") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* type_ptr = type.get();
    int idx = vm.register_native_class(std::move(type));
    Zeta::Value cls = vm.get_global(idx);

    // A kept adopted instance must survive GC with its host data intact.
    vm.push(Zeta::Value(int64_t(11)));
    vm.push(Zeta::Value(int64_t(22)));
    vm.push(cls);
    vm.new_instance(2);
    Zeta::Value* root = vm.push_temp_root();

    churn_old_generation(vm);
    CHECK(type_ptr->created == 1);
    CHECK(type_ptr->destroyed == 0);
    CHECK(root->type == Zeta::Value::Type::UserData);
    auto* kept = root->user_data_v;
    CHECK(static_cast<HostPoint*>(kept->data())->x == 11);
    CHECK(static_cast<HostPoint*>(kept->data())->y == 22);
    vm.pop_temp_root(root);

    // Unreachable adopted data should be destroyed during full GC.
    const int extra = 100;
    for (int i = 0; i < extra; ++i) {
        vm.push(cls);
        vm.new_instance(0);
        vm.pop();
    }
    CHECK(type_ptr->created == 1 + extra);

    churn_old_generation(vm);
    CHECK(type_ptr->destroyed == type_ptr->created);
}

TEST_CASE("UserData called from Zeta") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    g_host_points.clear();
    g_native_point_index = vm.register_native_class(std::make_unique<HostPointType>(&vm));

    vm.register_native_function("expect_eq", native_expect_eq);
    vm.register_native_function("make_point", native_make_point);

    auto module = load_script(vm, "userdata.zt");
    if (!module) {
        g_native_point_index = -1;
        return;
    }
    call_main(vm, *module);
    g_native_point_index = -1;
}

TEST_CASE("temporary roots") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);

    vm.new_str_obj("persistent");
    Zeta::Value* root = vm.push_temp_root();
    CHECK(root != nullptr);

    // Allocate heavily to trigger GC; the temp root must survive.
    for (int i = 0; i < 100000; ++i) {
        vm.new_str_obj("garbage");
        vm.pop();
    }

    CHECK(root->type == Zeta::Value::Type::StrObj);
    auto* str_obj = root->str_obj_v;
    CHECK(std::string(str_obj->data(), str_obj->length()) == "persistent");

    vm.pop_temp_root(root);
}

TEST_CASE("register function called from Zeta") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);
    vm.register_native_function("add", native_add);
    vm.register_native_function("expect_eq", native_expect_eq);

    auto module = load_script(vm, "native_function.zt");
    if (!module) return;
    call_main(vm, *module);
}

TEST_CASE("register native class called from Zeta") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);
    vm.register_native_function("expect_eq", native_expect_eq);
    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* type_ptr = type.get();
    vm.register_native_class(std::move(type));

    auto module = load_script(vm, "native_class.zt");
    if (!module) return;
    call_main(vm, *module);
    CHECK(type_ptr->created > 0);
}

TEST_CASE("calling a Zeta function from C++") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);
    auto module = load_script(vm, "zeta_function.zt");
    if (!module) return;

    int idx = vm.find_global(module->name, "multiply");
    CHECK(idx >= 0);

    vm.push(Zeta::Value(int64_t(6)));
    vm.push(Zeta::Value(int64_t(7)));
    vm.push(vm.get_global(idx));
    vm.call(2);
    Zeta::Value result = vm.pop();
    CHECK(result.type == Zeta::Value::Type::Int);
    CHECK(result.int_v == 42);
}

TEST_CASE("calling a Zeta method from C++") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);
    vm.register_native_function("expect_eq", native_expect_eq);
    auto module = load_script(vm, "zeta_class.zt");
    if (!module) return;

    int cls_idx = vm.find_global(module->name, "Calc");
    CHECK(cls_idx >= 0);

    vm.push(vm.get_global(cls_idx));
    vm.new_instance(0);
    Zeta::Value instance = vm.pop();

    vm.push(Zeta::Value(int64_t(10)));
    vm.push(Zeta::Value(int64_t(32)));
    vm.push(instance);
    vm.call_method("add", 2);
    Zeta::Value result = vm.pop();
    CHECK(result.type == Zeta::Value::Type::Int);
    CHECK(result.int_v == 42);
}

TEST_CASE("globals shared between C++ and Zeta") {
    Zeta::VM vm;
    vm.set_error_handler(error_handler);
    vm.register_native_function("expect_eq", native_expect_eq);
    auto module = load_script(vm, "zeta_global.zt");
    if (!module) return;

    int g_idx = vm.find_global(module->name, "g");
    CHECK(g_idx >= 0);

    Zeta::Value init = vm.get_global(g_idx);
    CHECK(init.type == Zeta::Value::Type::Int);
    CHECK(init.int_v == 0);

    vm.set_global(g_idx, Zeta::Value(int64_t(42)));
    Zeta::Value updated = vm.get_global(g_idx);
    CHECK(updated.type == Zeta::Value::Type::Int);
    CHECK(updated.int_v == 42);

    call_main(vm, *module);
}

// The Value formatter backs both print() and error messages: `{}` renders the
// value alone, `{:t}` adds the semantic type, and a trailing width truncates.
TEST_CASE("Value formatting") {
    Zeta::VM vm;

    CHECK(std::format("{}", Zeta::Value(int64_t(42))) == "42");
    CHECK(std::format("{}", Zeta::Value(-7.0)) == "-7.0");
    CHECK(std::format("{}", Zeta::Value(true)) == "true");
    CHECK(std::format("{}", Zeta::Value()) == "null");
    CHECK(std::format("{}", Zeta::Value(vm.intern_string("hi"))) == "hi");
    CHECK(std::format("{}", Zeta::Value::make_error(vm.intern_string("TypeError"))) == "<error: TypeError>");

    CHECK(std::format("{:t}", Zeta::Value(int64_t(42))) == "Int(42)");
    CHECK(std::format("{:t}", Zeta::Value(vm.intern_string("hi"))) == "String(\"hi\")");
    CHECK(std::format("{:t}", Zeta::Value::make_error(vm.intern_string("TypeError"))) == "Error(<error: TypeError>)");

    CHECK(std::format("{:5}", Zeta::Value(vm.intern_string("abcdefgh"))) == "ab...");
    CHECK(std::format("{:3}", Zeta::Value(vm.intern_string("abcdefgh"))) == "abc");
    CHECK(std::format("{:20}", Zeta::Value(vm.intern_string("short"))) == "short");
    // Truncation counts characters, not bytes, so a multi-byte character is never split.
    CHECK(std::format("{:4}", Zeta::Value(vm.intern_string("你好，世界"))) == "你...");

    CHECK(std::format("{:t14}", Zeta::Value(vm.intern_string("abcdefgh"))) == "String(\"abc...");

    vm.new_array(2);
    Zeta::Value arr = vm.pop();
    arr.array_v->set(0, Zeta::Value(int64_t(1)));
    arr.array_v->set(1, Zeta::Value(vm.intern_string("x")));
    CHECK(std::format("{}", arr) == "[1, \"x\"]");
    CHECK(std::format("{:t}", arr) == "Array([1, \"x\"])");

    int fn_idx = vm.register_native_function("native_add", native_add);
    CHECK(std::format("{}", vm.get_global(fn_idx)) == "<native function>");
    CHECK(std::format("{:t}", vm.get_global(fn_idx)) == "Function(<native function>)");

    auto type = std::make_unique<HostPointType>(&vm);
    int cls_idx = vm.register_native_class(std::move(type));
    CHECK(std::format("{}", vm.get_global(cls_idx)) == "<native class NativePoint>");
    CHECK(std::format("{:t}", vm.get_global(cls_idx)) == "Class(<native class NativePoint>)");
}
