// C++ interop test host (see tests/README.md, section "C++ 互操作测试").
//
// Links against zeta_core and exercises the public C++-host interop surface
// declared in src/vm/vm.h: register_function / register_native_class /
// register_native_method / borrow_user_data / call / call_method / get_local /
// set_local / intern_string / temp roots / stack ops / globals.
//
// Zeta-side scripts live next to this file as *.zt and are compiled via
// compile_module; their path is resolved through the CPP_TEST_DIR macro set by
// tests/cpp/CMakeLists.txt, so the working directory does not matter.

#include <cstdint>
#include <format>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "zeta/vm/vm.h"
#include "zeta/compiler/compiler.h"
#include "zeta/compiler/bytecode.h"

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const char* what) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cout << "  FAIL: " << what << "\n";
    }
}

void begin_test(const char* name) {
    std::cout << "== " << name << " ==\n";
}

// Errors are deliberately silenced: each test verifies outcomes through
// check()/return values, and negative-path cases trigger errors on purpose.
// TODO: 不要忽略错误
void silent_error_handler(const Zeta::VM::Error&) {}

std::string script_path(const std::string& file) {
    return std::string(CPP_TEST_DIR) + "/" + file;
}

std::unique_ptr<Zeta::Module> load_script(Zeta::VM& vm, const std::string& file) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = Zeta::compile_module(script_path(file), &error);
    if (!module) {
        check(false, ("compile " + file + ": " + error).c_str());
        return nullptr;
    }
    vm.load_module(module.get());
    return module;
}

// Call the module's main() (0 arguments).
// NOTE: 本函数内部已弹出 main() 的返回值, 调用方不需要再 pop.
void call_main(Zeta::VM& vm, const Zeta::Module& module) {
    int main_idx = vm.find_global(module.name, "main");
    vm.push(vm.get_global(main_idx));
    vm.call(0);
    vm.pop();
}

// ---- native functions registered into the VM by the tests ----
//
// Args may be read with pop() (last-pushed first) or get_local(i)
// (base[0] is the first pushed arg; for methods base[0] is `this`).

// add(a, b) -> a + b
void native_add(Zeta::VM* vm, int argc) {
    Zeta::Value a = vm->get_local(0);
    Zeta::Value b = vm->get_local(1);
    vm->push(Zeta::Value(a.int_v + b.int_v));
}

// expect_eq(a, b): asserts Value equality (type + payload).
void native_expect_eq(Zeta::VM* vm, int argc) {
    Zeta::Value a = vm->get_local(0);
    Zeta::Value b = vm->get_local(1);
    check(a == b, "expect_eq()");
    vm->push(Zeta::Value());
}

// mul(a, b) -> a * b; attached to a Zeta class by register_native_method,
// so argc = 实参个数 + 1 (this), and this is local 0.
void native_mul(Zeta::VM* vm, int argc) {
    check(argc == 3, "mul argc == 3 (this + a + b)");
    Zeta::Value a = vm->get_local(1);
    Zeta::Value b = vm->get_local(2);
    check(a.type == Zeta::Value::Type::Int && b.type == Zeta::Value::Type::Int,
          "mul 参数为 Int");
    vm->push(Zeta::Value(a.int_v * b.int_v));
}

// ---- UserData / NativeClass fixtures ----

struct HostPoint {
    int64_t x = 1;
    int64_t y = 2;
    int64_t iter_pos = 0; // protocol iterator cursor for _iter/_next
};

// NativeClass bound to a VM; field get pushes to the operand stack, field set
// receives the value as a parameter, methods run on a native frame
// [this(UserData), args...]. Protocol names _equals/_iter/_next are invoked
// by the VM for == / for-in.
//
// The VM owns the NativeClass (register_native_class takes ownership) and also
// owns the HostPoint instances created by create(), destroying them through
// destroy() once the wrapping UserData becomes unreachable.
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

    int created = 0;   // create() 调用次数
    int destroyed = 0; // destroy() 调用次数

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

// Registered native class index, shared with make_point() so Zeta scripts can
// allocate *borrowed* UserData instances (host-owned HostPoint).
int g_native_point_index = -1;
std::vector<std::unique_ptr<HostPoint>> g_host_points;

// make_point() -> UserData(NativePoint) wrapping a fresh host-owned HostPoint{x=1,y=2}
void native_make_point(Zeta::VM* vm, int argc) {
    auto pt = std::make_unique<HostPoint>();
    HostPoint* raw = pt.get();
    g_host_points.push_back(std::move(pt));
    if (g_native_point_index < 0) {
        throw Zeta::RuntimeException(Zeta::VM::Error::Type::Name, "make_point: NativePoint not registered");
    }
    // borrow_user_data() 从栈顶取 NativeClass, 结果压回栈顶作为返回值
    vm->push(vm->get_global(g_native_point_index));
    vm->borrow_user_data(raw);
}

// 分配大对象 (> ZETA_GC_BIG_OBJECT) 直入老年代, 用于压出 full GC.
// adopted UserData 的宿主数据只在 full GC 时回收, 因此测试需要真的触发它.
void churn_old_generation(Zeta::VM& vm, int rounds = 5000) {
    std::string big(1024, 'x');
    for (int i = 0; i < rounds; ++i) {
        vm.new_str_obj(big);
        vm.pop();
    }
}

// ---- test cases ----

void test_stack_ops() {
    begin_test("stack ops (push/peek/pop)");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    vm.push(Zeta::Value(int64_t(10)));
    vm.push(Zeta::Value(int64_t(20)));
    vm.push(Zeta::Value(int64_t(30)));
    vm.push(Zeta::Value(int64_t(40)));
    vm.push(Zeta::Value(int64_t(50)));

    check(vm.peek(-1)->int_v == 50, "peek(-1) == 50");
    check(vm.peek(-2)->int_v == 40, "peek(-2) == 40");
    check(vm.peek(-3)->int_v == 30, "peek(-3) == 30");

    check(vm.pop().int_v == 50, "pop() == 50");

    // pop(count) pops multiple values at once.
    vm.pop(2); // 弹出 40、30
    check(vm.peek(-1)->int_v == 20, "pop(2) 后 peek(-1) == 20");

    // push() returns the slot; it can be written in place.
    Zeta::Value* slot = vm.push(Zeta::Value(int64_t(5)));
    *slot = Zeta::Value(int64_t(7));
    check(vm.peek(-1)->int_v == 7, "push() 返回槽位可原地改写");
    vm.pop(3);
}

void test_intern_string() {
    begin_test("internString");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    Zeta::String* a = vm.intern_string("abc");
    Zeta::String* b = vm.intern_string("abc");
    check(a == b, "internString 相同内容返回同一指针");
    check(std::string(a->data(), a->length()) == "abc", "internString 内容正确");

    vm.new_str_obj("abc");
    Zeta::Value str_obj_val = vm.pop();
    auto* str_obj = str_obj_val.str_obj_v;
    Zeta::String* c = vm.intern_string(str_obj);
    check(c == a, "internString(StrObj*) 与 internString(str) 返回同一指针");
}

void test_new_objects() {
    begin_test("newArray / newMap / newStrObj");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    vm.new_array();
    Zeta::Value arr = vm.pop();
    check(arr.type == Zeta::Value::Type::Array,
          "newArray() 类型为 Array");
    check(arr.array_v->size() == 0, "newArray() 大小为 0");

    vm.new_array(5);
    Zeta::Value arr5 = vm.pop();
    check(arr5.type == Zeta::Value::Type::Array,
          "newArray(5) 类型为 Array");
    check(arr5.array_v->size() == 5, "newArray(5) 大小为 5");

    vm.new_map();
    Zeta::Value map = vm.pop();
    check(map.type == Zeta::Value::Type::Map,
          "newMap() 类型为 Map");

    vm.new_str_obj("hello");
    Zeta::Value str = vm.pop();
    check(str.type == Zeta::Value::Type::StrObj,
          "newStrObj() 类型为 StrObj");
    auto* str_obj = str.str_obj_v;
    check(std::string(str_obj->data(), str_obj->length()) == "hello",
          "newStrObj() 内容正确");
}

void test_register_function_cpp_call() {
    begin_test("registerFunction + C++ 调用");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    int idx = vm.register_native_function("add", native_add);
    check(idx >= 0, "registerFunction 返回有效索引");
    check(vm.find_global("", "add") == idx, "findGlobal 返回相同索引");

    Zeta::Value fn = vm.get_global(idx);
    check(fn.type == Zeta::Value::Type::NativeFunc, "getGlobal 返回 NativeFunc");

    vm.push(Zeta::Value(int64_t(2)));
    vm.push(Zeta::Value(int64_t(3)));
    vm.push(fn);
    vm.call(2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.int_v == 5,
          "C++ 调用 add(2,3) == 5");
}

void test_register_native_class_cpp_call() {
    begin_test("registerNativeClass + C++ 调用");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* type_ptr = type.get();
    int idx = vm.register_native_class(std::move(type));
    check(idx >= 0, "registerNativeClass 返回有效索引");
    check(vm.find_global("", "NativePoint") == idx, "findGlobal 返回相同索引");

    Zeta::Value cls = vm.get_global(idx);
    check(cls.type == Zeta::Value::Type::NativeClass, "getGlobal 返回 NativeClass");
    check(static_cast<bool>(cls), "NativeClass 真值为 true");

    // 无参构造: 使用 create() 的默认值
    vm.push(cls);
    vm.new_instance(0);
    Zeta::Value ud_val = vm.pop();
    check(ud_val.type == Zeta::Value::Type::UserData, "newInstance(0) 产出 UserData");
    auto* ud = ud_val.user_data_v;
    check(ud->is_adopted(), "newInstance 产出的 UserData 为 adopted");
    check(ud->native_class() == type_ptr, "getNativeType() 返回注册的类型");
    check(static_cast<HostPoint*>(ud->data())->x == 1, "默认 x == 1");
    check(static_cast<HostPoint*>(ud->data())->y == 2, "默认 y == 2");

    vm.push(ud_val);
    vm.call_method("get_x", 0);
    Zeta::Value x = vm.pop();
    check(x.type == Zeta::Value::Type::Int && x.int_v == 1, "callMethod get_x == 1");

    // 带参构造: NativePoint(5, 6)
    vm.push(Zeta::Value(int64_t(5)));
    vm.push(Zeta::Value(int64_t(6)));
    vm.push(cls);
    vm.new_instance(2);
    Zeta::Value ud2_val = vm.pop();
    auto* ud2 = ud2_val.user_data_v;
    check(static_cast<HostPoint*>(ud2->data())->x == 5, "newInstance(2) 传入 x == 5");
    check(static_cast<HostPoint*>(ud2->data())->y == 6, "newInstance(2) 传入 y == 6");

    // call() 只接受函数值: 类(含 NativeClass)不通过 call() 创建对象, 该语义由 new_instance 承担
    vm.push(Zeta::Value(int64_t(7)));
    vm.push(Zeta::Value(int64_t(8)));
    vm.push(cls);
    vm.call(2);
    bool call_rejected = vm.pop().type == Zeta::Value::Type::Error;
    check(call_rejected, "call() 传入 NativeClass 值 -> Error");
    check(type_ptr->created == 2, "call() 失败时不会调用 create()");
}

void test_register_native_method() {
    begin_test("registerNativeMethod + Zeta/C++ 调用");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);
    vm.register_native_function("expect_eq", native_expect_eq);

    auto module = load_script(vm, "zeta_class.zt");
    if (!module) return;

    int cls_idx = vm.find_global(module->name, "Calc");
    check(cls_idx >= 0, "findGlobal Calc");

    // 挂载原生方法: 调用前先把 Class 压栈, register_native_method 会弹出它
    vm.push(vm.get_global(cls_idx));
    vm.register_native_method("mul", native_mul);

    // 脚本 main() 内部通过 `c.mul(6, 7)` 调用刚挂载的原生方法
    call_main(vm, *module);

    // C++ 侧直接调用: 先压参数, 再压实例, 最后 call_method
    vm.push(Zeta::Value(int64_t(9)));
    vm.push(Zeta::Value(int64_t(4)));
    vm.push(vm.get_global(cls_idx));
    vm.new_instance(0);
    vm.call_method("mul", 2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.int_v == 36,
          "Calc.mul(9,4) == 36");

    // 栈顶不是 Class 时报错, 不崩溃
    vm.push(Zeta::Value(int64_t(1)));
    vm.register_native_method("mul", native_mul);
}

// swap_locals(a, b): reads both args via get_local, writes them back with set_local, returns a-b.
void native_swap_locals(Zeta::VM* vm, int argc) {
    check(argc == 2, "swap_locals argc == 2");
    Zeta::Value a = vm->get_local(0);
    Zeta::Value b = vm->get_local(1);
    vm->set_local(0, b);
    vm->set_local(1, a);
    vm->push(Zeta::Value(a.int_v - b.int_v));
}

void test_get_set_local() {
    begin_test("getLocal / setLocal");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    int idx = vm.register_native_function("swap_locals", native_swap_locals);
    check(idx >= 0, "registerFunction swap_locals");

    vm.push(Zeta::Value(int64_t(3)));
    vm.push(Zeta::Value(int64_t(10)));
    vm.push(vm.get_global(idx));
    vm.call(2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.int_v == -7,
          "swap_locals(3,10) 返回 a-b == -7");

    // After the call the native frame is gone; caller frame is intact.
    vm.push(Zeta::Value(int64_t(1)));
    check(vm.peek(-1)->int_v == 1, "原生帧弹出后调用方栈帧仍可用");
    vm.pop();
}

void test_borrowed_user_data_cpp() {
    begin_test("borrowed UserData / NativeType (C++ 侧)");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* type_ptr = type.get();
    int idx = vm.register_native_class(std::move(type));
    HostPoint pt{3, 4};

    vm.push(vm.get_global(idx));
    vm.borrow_user_data(&pt);
    Zeta::Value ud_val = vm.pop();
    check(ud_val.type == Zeta::Value::Type::UserData, "borrowUserData 类型为 UserData");
    check(static_cast<bool>(ud_val), "UserData 真值为 true");

    auto ud_opt = ud_val.as<Zeta::UserData*>();
    check(ud_opt.has_value(), "Value::as<UserData*>()");
    check(ud_opt && (*ud_opt)->data() == &pt, "getData() 返回宿主指针");
    check(ud_opt && (*ud_opt)->native_class() == type_ptr, "getNativeType() 返回类型");
    check(ud_opt && !(*ud_opt)->is_adopted(), "borrowUserData 产出非 adopted UserData");

    // Field get via UserData wrapper (result pushed on current frame stack).
    if (ud_opt) {
        (*ud_opt)->get_field(vm.intern_string("x"));
        Zeta::Value x = vm.pop();
        check(x.type == Zeta::Value::Type::Int && x.int_v == 3, "getField(x) == 3");

        (*ud_opt)->set_field(vm.intern_string("x"), Zeta::Value(int64_t(30)));
        check(pt.x == 30, "setField 直接写入宿主数据");
        (*ud_opt)->get_field(vm.intern_string("x"));
        x = vm.pop();
        check(x.int_v == 30, "getField 读回 30");
    }

    // call_method via VM (independent native frame).
    vm.push(ud_val);
    vm.call_method("get_y", 0);
    Zeta::Value y = vm.pop();
    check(y.type == Zeta::Value::Type::Int && y.int_v == 4, "callMethod get_y == 4");

    vm.push(ud_val);
    vm.call_method("sum", 0);
    Zeta::Value sum = vm.pop();
    check(sum.type == Zeta::Value::Type::Int && sum.int_v == 34, "callMethod sum == 30+4");

    vm.push(Zeta::Value(int64_t(99)));
    vm.push(ud_val);
    vm.call_method("set_x", 1);
    vm.pop();
    check(pt.x == 99, "callMethod set_x 写入宿主数据");

    // Note: data 不可为空 (assert), 这里不测试空指针, 只测试栈顶类型错误.

    // Negative: stack top is not a NativeClass.
    vm.push(Zeta::Value(int64_t(1)));
    vm.borrow_user_data(&pt);
    check(vm.pop().type == Zeta::Value::Type::Error, "borrowUserData 非 NativeClass -> Error");

    // The host owns `pt`: bracket the checks with a full GC.
    churn_old_generation(vm, 1000);
    check(type_ptr->destroyed == 0, "borrowed UserData 的宿主数据不被 GC 销毁");
}

void test_adopted_user_data_cpp() {
    begin_test("adopted UserData / GC 生命周期");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* type_ptr = type.get();
    int idx = vm.register_native_class(std::move(type));
    Zeta::Value cls = vm.get_global(idx);

    // 1) 保留一个 adopted 实例, 跨 GC 后宿主数据必须仍然有效
    vm.push(Zeta::Value(int64_t(11)));
    vm.push(Zeta::Value(int64_t(22)));
    vm.push(cls);
    vm.new_instance(2);
    Zeta::Value* root = vm.push_temp_root();

    churn_old_generation(vm);
    check(type_ptr->created == 1, "create() 只调用一次");
    check(type_ptr->destroyed == 0, "仍可达的 adopted 数据不被销毁");
    check(root->type == Zeta::Value::Type::UserData, "adopted UserData 跨 GC 存活");
    auto* kept = root->user_data_v;
    check(static_cast<HostPoint*>(kept->data())->x == 11, "跨 GC 后 x == 11");
    check(static_cast<HostPoint*>(kept->data())->y == 22, "跨 GC 后 y == 22");
    vm.pop_temp_root(root);

    // 2) 丢弃引用后, 不可达的 adopted 数据应在 full GC 时被销毁
    const int extra = 100;
    for (int i = 0; i < extra; ++i) {
        vm.push(cls);
        vm.new_instance(0);
        vm.pop();
    }
    check(type_ptr->created == 1 + extra, "create() 调用次数增加");

    churn_old_generation(vm);
    check(type_ptr->destroyed == type_ptr->created,
          "不可达的 adopted UserData 全部被回收");
}

void test_user_data_zeta() {
    begin_test("UserData / NativeType (Zeta 调用)");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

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

void test_temp_root() {
    begin_test("pushTempRoot / popTempRoot");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);

    vm.new_str_obj("persistent");
    Zeta::Value* root = vm.push_temp_root();
    check(root != nullptr, "pushTempRoot 返回指针");

    // Allocate heavily to trigger GC; the temp root must survive.
    for (int i = 0; i < 100000; ++i) {
        vm.new_str_obj("garbage");
        vm.pop();
    }

    check(root->type == Zeta::Value::Type::StrObj, "临时根类型仍为 StrObj");
    auto* str_obj = root->str_obj_v;
    check(std::string(str_obj->data(), str_obj->length()) == "persistent",
          "临时根对象跨 GC 存活");

    vm.pop_temp_root(root);
}

void test_register_function_zeta_call() {
    begin_test("registerFunction + Zeta 调用");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);
    vm.register_native_function("add", native_add);
    vm.register_native_function("expect_eq", native_expect_eq);

    auto module = load_script(vm, "native_function.zt");
    if (!module) return;
    call_main(vm, *module);
}

void test_register_native_class_zeta_call() {
    begin_test("registerNativeClass + Zeta 调用");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);
    vm.register_native_function("expect_eq", native_expect_eq);
    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* type_ptr = type.get();
    vm.register_native_class(std::move(type));

    auto module = load_script(vm, "native_class.zt");
    if (!module) return;
    call_main(vm, *module);
    check(type_ptr->created > 0, "Zeta 侧 NativePoint() 调用了 create()");
}

void test_cpp_call_zeta_function() {
    begin_test("C++ 调用 Zeta 函数");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);
    auto module = load_script(vm, "zeta_function.zt");
    if (!module) return;

    int idx = vm.find_global(module->name, "multiply");
    check(idx >= 0, "findGlobal multiply");

    vm.push(Zeta::Value(int64_t(6)));
    vm.push(Zeta::Value(int64_t(7)));
    vm.push(vm.get_global(idx));
    vm.call(2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.int_v == 42,
          "multiply(6,7) == 42");
}

void test_cpp_call_zeta_method() {
    begin_test("C++ 调用 Zeta 方法");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);
    vm.register_native_function("expect_eq", native_expect_eq);
    auto module = load_script(vm, "zeta_class.zt");
    if (!module) return;

    int cls_idx = vm.find_global(module->name, "Calc");
    check(cls_idx >= 0, "findGlobal Calc");

    vm.push(vm.get_global(cls_idx));
    vm.new_instance(0);
    Zeta::Value instance = vm.pop();

    vm.push(Zeta::Value(int64_t(10)));
    vm.push(Zeta::Value(int64_t(32)));
    vm.push(instance);
    vm.call_method("add", 2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.int_v == 42,
          "Calc.add(10,32) == 42");
}

void test_get_set_global() {
    begin_test("getGlobal / setGlobal 跨 C++/Zeta");
    Zeta::VM vm;
    vm.set_error_handler(silent_error_handler);
    vm.register_native_function("expect_eq", native_expect_eq);
    auto module = load_script(vm, "zeta_global.zt");
    if (!module) return;

    int g_idx = vm.find_global(module->name, "g");
    check(g_idx >= 0, "findGlobal g");

    Zeta::Value init = vm.get_global(g_idx);
    check(init.type == Zeta::Value::Type::Int && init.int_v == 0, "g 初始为 0");

    vm.set_global(g_idx, Zeta::Value(int64_t(42)));
    Zeta::Value updated = vm.get_global(g_idx);
    check(updated.type == Zeta::Value::Type::Int && updated.int_v == 42,
          "setGlobal 后 getGlobal 读到 42");

    // The script's main() reads g and asserts it equals 42.
    call_main(vm, *module);
}

// The Value formatter backs both print() and the error messages: `{}` renders the value
// alone, `{:t}` adds the semantic type, and a trailing width truncates the rendering.
void test_value_formatting() {
    begin_test("Value 格式化 (std::format)");
    Zeta::VM vm;

    check(std::format("{}", Zeta::Value(int64_t(42))) == "42", "{} Int");
    check(std::format("{}", Zeta::Value(-7.0)) == "-7.0", "{} Float 带小数点");
    check(std::format("{}", Zeta::Value(true)) == "true", "{} Bool");
    check(std::format("{}", Zeta::Value()) == "null", "{} Null");
    check(std::format("{}", Zeta::Value(vm.intern_string("hi"))) == "hi", "{} String 顶层不加引号");
    check(std::format("{}", Zeta::Value::make_error(vm.intern_string("TypeError"))) ==
              "<error: TypeError>",
          "{} Error");

    check(std::format("{:t}", Zeta::Value(int64_t(42))) == "Int(42)", "{:t} Int 显示类型");
    check(std::format("{:t}", Zeta::Value(vm.intern_string("hi"))) == "String(\"hi\")",
          "{:t} String 显示类型且加引号");
    check(std::format("{:t}", Zeta::Value::make_error(vm.intern_string("TypeError"))) ==
              "Error(<error: TypeError>)",
          "{:t} Error 显示类型");

    // A trailing width truncates and marks the cut with '...'.
    check(std::format("{:5}", Zeta::Value(vm.intern_string("abcdefgh"))) == "ab...", "{:5} 截断");
    check(std::format("{:3}", Zeta::Value(vm.intern_string("abcdefgh"))) == "abc",
          "{:3} 截断且放不下省略标记");
    check(std::format("{:20}", Zeta::Value(vm.intern_string("short"))) == "short", "未超限时不截断");
    // Truncation counts characters, not bytes, so a multi-byte character is never split.
    check(std::format("{:4}", Zeta::Value(vm.intern_string("中文中文中文"))) == "中...",
          "{:4} 按字符截断 UTF-8");

    check(std::format("{:t14}", Zeta::Value(vm.intern_string("abcdefgh"))) == "String(\"abc...",
          "{:t14} 同时显示类型与截断");

    // Containers render their content; a nested String is quoted.
    vm.new_array(2);
    Zeta::Value arr = vm.pop();
    arr.array_v->set(0, Zeta::Value(int64_t(1)));
    arr.array_v->set(1, Zeta::Value(vm.intern_string("x")));
    check(std::format("{}", arr) == "[1, \"x\"]", "{} Array 内层字符串加引号");
    check(std::format("{:t}", arr) == "Array([1, \"x\"])", "{:t} Array 显示类型");

    // Native functions and native classes report what they are.
    int fn_idx = vm.register_native_function("native_add", native_add);
    check(std::format("{}", vm.get_global(fn_idx)) == "<native function>", "{} 原生函数");
    check(std::format("{:t}", vm.get_global(fn_idx)) == "Function(<native function>)", "{:t} 原生函数");

    auto type = std::make_unique<HostPointType>(&vm);
    int cls_idx = vm.register_native_class(std::move(type));
    check(std::format("{}", vm.get_global(cls_idx)) == "<native class NativePoint>",
          "{} 原生类");
    check(std::format("{:t}", vm.get_global(cls_idx)) == "Class(<native class NativePoint>)", "{:t} 原生类");
}

} // namespace

int main() {
    test_stack_ops();
    test_intern_string();
    test_new_objects();
    test_register_function_cpp_call();
    test_register_native_class_cpp_call();
    test_register_native_method();
    test_get_set_local();
    test_borrowed_user_data_cpp();
    test_adopted_user_data_cpp();
    test_user_data_zeta();
    test_temp_root();
    test_register_function_zeta_call();
    test_register_native_class_zeta_call();
    test_cpp_call_zeta_function();
    test_cpp_call_zeta_method();
    test_get_set_global();
    test_value_formatting();

    int total = g_passed + g_failed;
    if (g_failed == 0) {
        std::cout << "cpp interop: all passed (" << g_passed << "/" << total << ")\n";
        return 0;
    }
    std::cout << "cpp interop: " << g_passed << "/" << total << " passed, "
              << g_failed << " failed\n";
    return 1;
}
