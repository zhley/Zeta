// C++ interop test host (see tests/README.md, section "C++ 互操作测试").
//
// Links against zeta_core and exercises the public C++-host interop surface
// declared in src/vm/vm.h: registerFunction / registerNativeClass /
// registerNativeMethod / borrowUserData / call / callMethod / getLocal /
// setLocal / internString / temp roots / stack ops / globals.
//
// Zeta-side scripts live next to this file as *.zt and are compiled via
// compileModule; their path is resolved through the CPP_TEST_DIR macro set by
// tests/cpp/CMakeLists.txt, so the working directory does not matter.

#include <cstdint>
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

void beginTest(const char* name) {
    std::cout << "== " << name << " ==\n";
}

// Errors are deliberately silenced: each test verifies outcomes through
// check()/return values, and negative-path cases trigger errors on purpose.
// TODO: 不要忽略错误
void silentErrorHandler(const Zeta::VM::Error&) {}

std::string scriptPath(const std::string& file) {
    return std::string(CPP_TEST_DIR) + "/" + file;
}

std::unique_ptr<Zeta::Module> loadScript(Zeta::VM& vm, const std::string& file) {
    std::string error;
    std::unique_ptr<Zeta::Module> module = Zeta::compileModule(scriptPath(file), &error);
    if (!module) {
        check(false, ("compile " + file + ": " + error).c_str());
        return nullptr;
    }
    vm.loadModule(module.get());
    return module;
}

// Call the module's main() (0 arguments).
// NOTE: 本函数内部已弹出 main() 的返回值, 调用方不需要再 pop.
void callMain(Zeta::VM& vm, const Zeta::Module& module) {
    int mainIdx = vm.findGlobal(module.name, "main");
    vm.push(vm.getGlobal(mainIdx));
    vm.call(0);
    vm.pop();
}

// ---- native functions registered into the VM by the tests ----
//
// Args may be read with pop() (last-pushed first) or getLocal(i)
// (base[0] is the first pushed arg; for methods base[0] is `this`).

// add(a, b) -> a + b
void nativeAdd(Zeta::VM* vm, int argc) {
    Zeta::Value a = vm->getLocal(0);
    Zeta::Value b = vm->getLocal(1);
    vm->push(Zeta::Value(a.intValue + b.intValue));
}

// expect_eq(a, b): asserts Value equality (type + payload).
void nativeExpectEq(Zeta::VM* vm, int argc) {
    Zeta::Value a = vm->getLocal(0);
    Zeta::Value b = vm->getLocal(1);
    check(a == b, "expect_eq()");
    vm->push(Zeta::Value());
}

// mul(a, b) -> a * b; attached to a Zeta class by registerNativeMethod,
// so argc = 实参个数 + 1 (this), and this is local 0.
void nativeMul(Zeta::VM* vm, int argc) {
    check(argc == 3, "mul argc == 3 (this + a + b)");
    Zeta::Value a = vm->getLocal(1);
    Zeta::Value b = vm->getLocal(2);
    check(a.type == Zeta::Value::Type::Int && b.type == Zeta::Value::Type::Int,
          "mul 参数为 Int");
    vm->push(Zeta::Value(a.intValue * b.intValue));
}

// ---- UserData / NativeType fixtures ----

struct HostPoint {
    int64_t x = 1;
    int64_t y = 2;
    int64_t iterPos = 0; // protocol iterator cursor for _iter/_next
};

// NativeType bound to a VM; field get pushes to the operand stack, field set
// receives the value as a parameter, methods run on a native frame
// [this(UserData), args...]. Protocol names _equals/_iter/_next are invoked
// by the VM for == / for-in.
//
// The VM owns the NativeType (registerNativeClass takes ownership) and also
// owns the HostPoint instances created by create(), destroying them through
// destroy() once the wrapping UserData becomes unreachable.
class HostPointType : public Zeta::NativeType {
public:
    explicit HostPointType(Zeta::VM* vm) : Zeta::NativeType("NativePoint", vm) {
        nameX = vm->internString("x");
        nameY = vm->internString("y");
        nameGetX = vm->internString("get_x");
        nameGetY = vm->internString("get_y");
        nameSetX = vm->internString("set_x");
        nameSum = vm->internString("sum");
        nameEquals = vm->internString("_equals");
        nameIter = vm->internString("_iter");
        nameNext = vm->internString("_next");
    }

    // Called by the VM for `NativePoint()` / `NativePoint(x, y)`.
    // Must not call any VM API.
    void* create(const Zeta::Value* args, int argc) override {
        auto* p = new HostPoint();
        if (argc >= 2) {
            if (args[0].type == Zeta::Value::Type::Int) p->x = args[0].intValue;
            if (args[1].type == Zeta::Value::Type::Int) p->y = args[1].intValue;
        }
        ++created;
        return p;
    }

    void destroy(void* instance) override {
        ++destroyed;
        delete static_cast<HostPoint*>(instance);
    }

    void getField(void* instance, Zeta::String* fieldName) override {
        auto* p = static_cast<HostPoint*>(instance);
        if (fieldName == nameX) {
            vm->push(Zeta::Value(p->x));
        } else if (fieldName == nameY) {
            vm->push(Zeta::Value(p->y));
        } else {
            vm->push(Zeta::Value::Error);
        }
    }

    void setField(void* instance, Zeta::String* fieldName, const Zeta::Value& value) override {
        auto* p = static_cast<HostPoint*>(instance);
        if (value.type != Zeta::Value::Type::Int) {
            vm->reportError("HostPoint.setField: value must be Int");
            return;
        }
        if (fieldName == nameX) {
            p->x = value.intValue;
        } else if (fieldName == nameY) {
            p->y = value.intValue;
        } else {
            vm->reportError("HostPoint.setField: unknown field");
        }
    }

    void callMethod(void* instance, Zeta::String* methodName, int argc) override {
        auto* p = static_cast<HostPoint*>(instance);
        if (methodName == nameGetX) {
            if (argc != 0) {
                vm->reportError("HostPoint.get_x: argc must be 0");
                vm->push(Zeta::Value::Error);
                return;
            }
            vm->push(Zeta::Value(p->x));
        } else if (methodName == nameGetY) {
            if (argc != 0) {
                vm->reportError("HostPoint.get_y: argc must be 0");
                vm->push(Zeta::Value::Error);
                return;
            }
            vm->push(Zeta::Value(p->y));
        } else if (methodName == nameSetX) {
            if (argc != 1) {
                vm->reportError("HostPoint.set_x: argc must be 1 (v, excluding this)");
                vm->push(Zeta::Value::Error);
                return;
            }
            Zeta::Value v = vm->getLocal(1);
            if (v.type != Zeta::Value::Type::Int) {
                vm->reportError("HostPoint.set_x: v must be Int");
                vm->push(Zeta::Value::Error);
                return;
            }
            p->x = v.intValue;
            vm->push(Zeta::Value::Null);
        } else if (methodName == nameSum) {
            if (argc != 0) {
                vm->reportError("HostPoint.sum: argc must be 0");
                vm->push(Zeta::Value::Error);
                return;
            }
            vm->push(Zeta::Value(p->x + p->y));
        } else if (methodName == nameEquals) {
            // _equals(other) -> Bool; used by == / !=
            if (argc != 1) {
                vm->reportError("HostPoint._equals: argc must be 1 (other, excluding this)");
                vm->push(Zeta::Value::Error);
                return;
            }
            Zeta::Value other = vm->getLocal(1);
            bool eq = false;
            if (other.isUserData()) {
                auto* oud = static_cast<Zeta::UserData*>(other.ptrValue);
                if (oud->getNativeType() == this) {
                    auto* op = static_cast<HostPoint*>(oud->getData());
                    eq = (p->x == op->x && p->y == op->y);
                }
            }
            vm->push(Zeta::Value(eq));
        } else if (methodName == nameIter) {
            // _iter() -> this (iterates x then y)
            if (argc != 0) {
                vm->reportError("HostPoint._iter: argc must be 0");
                vm->push(Zeta::Value::Error);
                return;
            }
            p->iterPos = 0;
            vm->push(vm->getLocal(0));
        } else if (methodName == nameNext) {
            // _next() -> Int or Error when exhausted
            if (argc != 0) {
                vm->reportError("HostPoint._next: argc must be 0");
                vm->push(Zeta::Value::Error);
                return;
            }
            if (p->iterPos == 0) {
                p->iterPos = 1;
                vm->push(Zeta::Value(p->x));
            } else if (p->iterPos == 1) {
                p->iterPos = 2;
                vm->push(Zeta::Value(p->y));
            } else {
                vm->push(Zeta::Value::Error);
            }
        } else {
            vm->reportError("HostPoint: unknown method");
            vm->push(Zeta::Value::Error);
        }
    }

    int created = 0;   // create() 调用次数
    int destroyed = 0; // destroy() 调用次数

private:
    Zeta::String* nameX = nullptr;
    Zeta::String* nameY = nullptr;
    Zeta::String* nameGetX = nullptr;
    Zeta::String* nameGetY = nullptr;
    Zeta::String* nameSetX = nullptr;
    Zeta::String* nameSum = nullptr;
    Zeta::String* nameEquals = nullptr;
    Zeta::String* nameIter = nullptr;
    Zeta::String* nameNext = nullptr;
};

// Registered native class index, shared with make_point() so Zeta scripts can
// allocate *borrowed* UserData instances (host-owned HostPoint).
int g_nativePointIndex = -1;
std::vector<std::unique_ptr<HostPoint>> g_hostPoints;

// make_point() -> UserData(NativePoint) wrapping a fresh host-owned HostPoint{x=1,y=2}
void nativeMakePoint(Zeta::VM* vm, int argc) {
    auto pt = std::make_unique<HostPoint>();
    HostPoint* raw = pt.get();
    g_hostPoints.push_back(std::move(pt));
    if (g_nativePointIndex < 0) {
        vm->reportError("make_point: NativePoint not registered");
        vm->push(Zeta::Value::Error);
        return;
    }
    // borrowUserData() 从栈顶取 NativeClass, 结果压回栈顶作为返回值
    vm->push(vm->getGlobal(g_nativePointIndex));
    vm->borrowUserData(raw);
}

// 分配大对象 (> ZETA_GC_BIG_OBJECT) 直入老年代, 用于压出 full GC.
// adopted UserData 的宿主数据只在 full GC 时回收, 因此测试需要真的触发它.
void churnOldGeneration(Zeta::VM& vm, int rounds = 5000) {
    std::string big(1024, 'x');
    for (int i = 0; i < rounds; ++i) {
        vm.newStrObj(big);
        vm.pop();
    }
}

// ---- test cases ----

void testStackOps() {
    beginTest("stack ops (push/peek/pop)");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    vm.push(Zeta::Value(int64_t(10)));
    vm.push(Zeta::Value(int64_t(20)));
    vm.push(Zeta::Value(int64_t(30)));
    vm.push(Zeta::Value(int64_t(40)));
    vm.push(Zeta::Value(int64_t(50)));

    check(vm.peek(-1)->intValue == 50, "peek(-1) == 50");
    check(vm.peek(-2)->intValue == 40, "peek(-2) == 40");
    check(vm.peek(-3)->intValue == 30, "peek(-3) == 30");

    check(vm.pop().intValue == 50, "pop() == 50");

    // pop(count) pops multiple values at once.
    vm.pop(2); // 弹出 40、30
    check(vm.peek(-1)->intValue == 20, "pop(2) 后 peek(-1) == 20");

    // push() returns the slot; it can be written in place.
    Zeta::Value* slot = vm.push(Zeta::Value(int64_t(5)));
    *slot = Zeta::Value(int64_t(7));
    check(vm.peek(-1)->intValue == 7, "push() 返回槽位可原地改写");
    vm.pop(3);
}

void testInternString() {
    beginTest("internString");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    Zeta::String* a = vm.internString("abc");
    Zeta::String* b = vm.internString("abc");
    check(a == b, "internString 相同内容返回同一指针");
    check(std::string(a->getData(), a->getLength()) == "abc", "internString 内容正确");

    vm.newStrObj("abc");
    Zeta::Value strObjVal = vm.pop();
    auto* strObj = static_cast<Zeta::StrObj*>(strObjVal.ptrValue);
    Zeta::String* c = vm.internString(strObj);
    check(c == a, "internString(StrObj*) 与 internString(str) 返回同一指针");
}

void testNewObjects() {
    beginTest("newArray / newMap / newStrObj");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    vm.newArray();
    Zeta::Value arr = vm.pop();
    check(arr.type == Zeta::Value::Type::Object &&
              arr.ptrValue->getType() == Zeta::Object::Type::Array,
          "newArray() 类型为 Array");
    check(static_cast<Zeta::Array*>(arr.ptrValue)->getSize() == 0, "newArray() 大小为 0");

    vm.newArray(5);
    Zeta::Value arr5 = vm.pop();
    check(arr5.type == Zeta::Value::Type::Object &&
              arr5.ptrValue->getType() == Zeta::Object::Type::Array,
          "newArray(5) 类型为 Array");
    check(static_cast<Zeta::Array*>(arr5.ptrValue)->getSize() == 5, "newArray(5) 大小为 5");

    vm.newMap();
    Zeta::Value map = vm.pop();
    check(map.type == Zeta::Value::Type::Object &&
              map.ptrValue->getType() == Zeta::Object::Type::Map,
          "newMap() 类型为 Map");

    vm.newStrObj("hello");
    Zeta::Value str = vm.pop();
    check(str.type == Zeta::Value::Type::Object &&
              str.ptrValue->getType() == Zeta::Object::Type::StrObj,
          "newStrObj() 类型为 StrObj");
    auto* strObj = static_cast<Zeta::StrObj*>(str.ptrValue);
    check(std::string(strObj->getData(), strObj->getLength()) == "hello",
          "newStrObj() 内容正确");
}

void testRegisterFunctionCppCall() {
    beginTest("registerFunction + C++ 调用");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    int idx = vm.registerFunction("add", nativeAdd);
    check(idx >= 0, "registerFunction 返回有效索引");
    check(vm.findGlobal("", "add") == idx, "findGlobal 返回相同索引");

    Zeta::Value fn = vm.getGlobal(idx);
    check(fn.type == Zeta::Value::Type::NativeFunc, "getGlobal 返回 NativeFunc");

    vm.push(Zeta::Value(int64_t(2)));
    vm.push(Zeta::Value(int64_t(3)));
    vm.push(fn);
    vm.call(2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.intValue == 5,
          "C++ 调用 add(2,3) == 5");
}

void testRegisterNativeClassCppCall() {
    beginTest("registerNativeClass + C++ 调用");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* typePtr = type.get();
    int idx = vm.registerNativeClass(std::move(type));
    check(idx >= 0, "registerNativeClass 返回有效索引");
    check(vm.findGlobal("", "NativePoint") == idx, "findGlobal 返回相同索引");

    Zeta::Value cls = vm.getGlobal(idx);
    check(cls.type == Zeta::Value::Type::NativeClass, "getGlobal 返回 NativeClass");
    check(static_cast<bool>(cls), "NativeClass 真值为 true");

    // 无参构造: 使用 create() 的默认值
    vm.push(cls);
    vm.newInstance(0);
    Zeta::Value udVal = vm.pop();
    check(udVal.isUserData(), "newInstance(0) 产出 UserData");
    auto* ud = static_cast<Zeta::UserData*>(udVal.ptrValue);
    check(ud->isAdopted(), "newInstance 产出的 UserData 为 adopted");
    check(ud->getNativeType() == typePtr, "getNativeType() 返回注册的类型");
    check(static_cast<HostPoint*>(ud->getData())->x == 1, "默认 x == 1");
    check(static_cast<HostPoint*>(ud->getData())->y == 2, "默认 y == 2");

    vm.push(udVal);
    vm.callMethod("get_x", 0);
    Zeta::Value x = vm.pop();
    check(x.type == Zeta::Value::Type::Int && x.intValue == 1, "callMethod get_x == 1");

    // 带参构造: NativePoint(5, 6)
    vm.push(Zeta::Value(int64_t(5)));
    vm.push(Zeta::Value(int64_t(6)));
    vm.push(cls);
    vm.newInstance(2);
    Zeta::Value ud2Val = vm.pop();
    auto* ud2 = static_cast<Zeta::UserData*>(ud2Val.ptrValue);
    check(static_cast<HostPoint*>(ud2->getData())->x == 5, "newInstance(2) 传入 x == 5");
    check(static_cast<HostPoint*>(ud2->getData())->y == 6, "newInstance(2) 传入 y == 6");

    // call() 只接受函数值: 类(含 NativeClass)不通过 call() 创建对象, 该语义由 newInstance 承担
    vm.push(Zeta::Value(int64_t(7)));
    vm.push(Zeta::Value(int64_t(8)));
    vm.push(cls);
    vm.call(2);
    bool callRejected = vm.pop().type == Zeta::Value::Type::Error;
    vm.pop(2); // 失败路径不清理实参
    check(callRejected, "call() 传入 NativeClass 值 -> Error");
    check(typePtr->created == 2, "call() 失败时不会调用 create()");
}

void testRegisterNativeMethod() {
    beginTest("registerNativeMethod + Zeta/C++ 调用");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);
    vm.registerFunction("expect_eq", nativeExpectEq);

    auto module = loadScript(vm, "zeta_class.zt");
    if (!module) return;

    int clsIdx = vm.findGlobal(module->name, "Calc");
    check(clsIdx >= 0, "findGlobal Calc");

    // 挂载原生方法: 调用前先把 Class 压栈, registerNativeMethod 会弹出它
    vm.push(vm.getGlobal(clsIdx));
    vm.registerNativeMethod("mul", nativeMul);

    // 脚本 main() 内部通过 `c.mul(6, 7)` 调用刚挂载的原生方法
    callMain(vm, *module);

    // C++ 侧直接调用: 先压参数, 再压实例, 最后 callMethod
    vm.push(Zeta::Value(int64_t(9)));
    vm.push(Zeta::Value(int64_t(4)));
    vm.push(vm.getGlobal(clsIdx));
    vm.newInstance(0);
    vm.callMethod("mul", 2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.intValue == 36,
          "Calc.mul(9,4) == 36");

    // 栈顶不是 Class 时报错, 不崩溃
    vm.push(Zeta::Value(int64_t(1)));
    vm.registerNativeMethod("mul", nativeMul);
}

// swap_locals(a, b): reads both args via getLocal, writes them back with setLocal, returns a-b.
void nativeSwapLocals(Zeta::VM* vm, int argc) {
    check(argc == 2, "swap_locals argc == 2");
    Zeta::Value a = vm->getLocal(0);
    Zeta::Value b = vm->getLocal(1);
    vm->setLocal(0, b);
    vm->setLocal(1, a);
    vm->push(Zeta::Value(a.intValue - b.intValue));
}

void testGetSetLocal() {
    beginTest("getLocal / setLocal");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    int idx = vm.registerFunction("swap_locals", nativeSwapLocals);
    check(idx >= 0, "registerFunction swap_locals");

    vm.push(Zeta::Value(int64_t(3)));
    vm.push(Zeta::Value(int64_t(10)));
    vm.push(vm.getGlobal(idx));
    vm.call(2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.intValue == -7,
          "swap_locals(3,10) 返回 a-b == -7");

    // After the call the native frame is gone; caller frame is intact.
    vm.push(Zeta::Value(int64_t(1)));
    check(vm.peek(-1)->intValue == 1, "原生帧弹出后调用方栈帧仍可用");
    vm.pop();
}

void testBorrowedUserDataCpp() {
    beginTest("borrowed UserData / NativeType (C++ 侧)");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* typePtr = type.get();
    int idx = vm.registerNativeClass(std::move(type));
    HostPoint pt{3, 4};

    vm.push(vm.getGlobal(idx));
    vm.borrowUserData(&pt);
    Zeta::Value udVal = vm.pop();
    check(udVal.isUserData(), "borrowUserData 结果 isUserData()");
    check(udVal.type == Zeta::Value::Type::Object &&
              udVal.ptrValue->getType() == Zeta::Object::Type::UserData,
          "borrowUserData 类型为 UserData");
    check(static_cast<bool>(udVal), "UserData 真值为 true");

    auto udOpt = udVal.as<Zeta::UserData*>();
    check(udOpt.has_value(), "Value::as<UserData*>()");
    check(udOpt && (*udOpt)->getData() == &pt, "getData() 返回宿主指针");
    check(udOpt && (*udOpt)->getNativeType() == typePtr, "getNativeType() 返回类型");
    check(udOpt && !(*udOpt)->isAdopted(), "borrowUserData 产出非 adopted UserData");

    // Field get via UserData wrapper (result pushed on current frame stack).
    if (udOpt) {
        (*udOpt)->getField(vm.internString("x"));
        Zeta::Value x = vm.pop();
        check(x.type == Zeta::Value::Type::Int && x.intValue == 3, "getField(x) == 3");

        (*udOpt)->setField(vm.internString("x"), Zeta::Value(int64_t(30)));
        check(pt.x == 30, "setField 直接写入宿主数据");
        (*udOpt)->getField(vm.internString("x"));
        x = vm.pop();
        check(x.intValue == 30, "getField 读回 30");
    }

    // callMethod via VM (independent native frame).
    vm.push(udVal);
    vm.callMethod("get_y", 0);
    Zeta::Value y = vm.pop();
    check(y.type == Zeta::Value::Type::Int && y.intValue == 4, "callMethod get_y == 4");

    vm.push(udVal);
    vm.callMethod("sum", 0);
    Zeta::Value sum = vm.pop();
    check(sum.type == Zeta::Value::Type::Int && sum.intValue == 34, "callMethod sum == 30+4");

    vm.push(Zeta::Value(int64_t(99)));
    vm.push(udVal);
    vm.callMethod("set_x", 1);
    vm.pop();
    check(pt.x == 99, "callMethod set_x 写入宿主数据");

    // Note: data 不可为空 (assert), 这里不测试空指针, 只测试栈顶类型错误.

    // Negative: stack top is not a NativeClass.
    vm.push(Zeta::Value(int64_t(1)));
    vm.borrowUserData(&pt);
    check(vm.pop().type == Zeta::Value::Type::Error, "borrowUserData 非 NativeClass -> Error");

    // The host owns `pt`: bracket the checks with a full GC.
    churnOldGeneration(vm, 1000);
    check(typePtr->destroyed == 0, "borrowed UserData 的宿主数据不被 GC 销毁");
}

void testAdoptedUserDataCpp() {
    beginTest("adopted UserData / GC 生命周期");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* typePtr = type.get();
    int idx = vm.registerNativeClass(std::move(type));
    Zeta::Value cls = vm.getGlobal(idx);

    // 1) 保留一个 adopted 实例, 跨 GC 后宿主数据必须仍然有效
    vm.push(Zeta::Value(int64_t(11)));
    vm.push(Zeta::Value(int64_t(22)));
    vm.push(cls);
    vm.newInstance(2);
    Zeta::Value* root = vm.pushTempRoot();

    churnOldGeneration(vm);
    check(typePtr->created == 1, "create() 只调用一次");
    check(typePtr->destroyed == 0, "仍可达的 adopted 数据不被销毁");
    check(root->isUserData(), "adopted UserData 跨 GC 存活");
    auto* kept = static_cast<Zeta::UserData*>(root->ptrValue);
    check(static_cast<HostPoint*>(kept->getData())->x == 11, "跨 GC 后 x == 11");
    check(static_cast<HostPoint*>(kept->getData())->y == 22, "跨 GC 后 y == 22");
    vm.popTempRoot(root);

    // 2) 丢弃引用后, 不可达的 adopted 数据应在 full GC 时被销毁
    const int extra = 100;
    for (int i = 0; i < extra; ++i) {
        vm.push(cls);
        vm.newInstance(0);
        vm.pop();
    }
    check(typePtr->created == 1 + extra, "create() 调用次数增加");

    churnOldGeneration(vm);
    check(typePtr->destroyed == typePtr->created,
          "不可达的 adopted UserData 全部被回收");
}

void testUserDataZeta() {
    beginTest("UserData / NativeType (Zeta 调用)");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    g_hostPoints.clear();
    g_nativePointIndex = vm.registerNativeClass(std::make_unique<HostPointType>(&vm));

    vm.registerFunction("expect_eq", nativeExpectEq);
    vm.registerFunction("make_point", nativeMakePoint);

    auto module = loadScript(vm, "userdata.zt");
    if (!module) {
        g_nativePointIndex = -1;
        return;
    }
    callMain(vm, *module);
    g_nativePointIndex = -1;
}

void testTempRoot() {
    beginTest("pushTempRoot / popTempRoot");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);

    vm.newStrObj("persistent");
    Zeta::Value* root = vm.pushTempRoot();
    check(root != nullptr, "pushTempRoot 返回指针");

    // Allocate heavily to trigger GC; the temp root must survive.
    for (int i = 0; i < 100000; ++i) {
        vm.newStrObj("garbage");
        vm.pop();
    }

    check(root->type == Zeta::Value::Type::Object &&
              root->ptrValue->getType() == Zeta::Object::Type::StrObj,
          "临时根类型仍为 StrObj");
    auto* strObj = static_cast<Zeta::StrObj*>(root->ptrValue);
    check(std::string(strObj->getData(), strObj->getLength()) == "persistent",
          "临时根对象跨 GC 存活");

    vm.popTempRoot(root);
}

void testRegisterFunctionZetaCall() {
    beginTest("registerFunction + Zeta 调用");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);
    vm.registerFunction("add", nativeAdd);
    vm.registerFunction("expect_eq", nativeExpectEq);

    auto module = loadScript(vm, "native_function.zt");
    if (!module) return;
    callMain(vm, *module);
}

void testRegisterNativeClassZetaCall() {
    beginTest("registerNativeClass + Zeta 调用");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);
    vm.registerFunction("expect_eq", nativeExpectEq);
    auto type = std::make_unique<HostPointType>(&vm);
    HostPointType* typePtr = type.get();
    vm.registerNativeClass(std::move(type));

    auto module = loadScript(vm, "native_class.zt");
    if (!module) return;
    callMain(vm, *module);
    check(typePtr->created > 0, "Zeta 侧 NativePoint() 调用了 create()");
}

void testCppCallZetaFunction() {
    beginTest("C++ 调用 Zeta 函数");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);
    auto module = loadScript(vm, "zeta_function.zt");
    if (!module) return;

    int idx = vm.findGlobal(module->name, "multiply");
    check(idx >= 0, "findGlobal multiply");

    vm.push(Zeta::Value(int64_t(6)));
    vm.push(Zeta::Value(int64_t(7)));
    vm.push(vm.getGlobal(idx));
    vm.call(2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.intValue == 42,
          "multiply(6,7) == 42");
}

void testCppCallZetaMethod() {
    beginTest("C++ 调用 Zeta 方法");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);
    vm.registerFunction("expect_eq", nativeExpectEq);
    auto module = loadScript(vm, "zeta_class.zt");
    if (!module) return;

    int clsIdx = vm.findGlobal(module->name, "Calc");
    check(clsIdx >= 0, "findGlobal Calc");

    vm.push(vm.getGlobal(clsIdx));
    vm.newInstance(0);
    Zeta::Value instance = vm.pop();

    vm.push(Zeta::Value(int64_t(10)));
    vm.push(Zeta::Value(int64_t(32)));
    vm.push(instance);
    vm.callMethod("add", 2);
    Zeta::Value result = vm.pop();
    check(result.type == Zeta::Value::Type::Int && result.intValue == 42,
          "Calc.add(10,32) == 42");
}

void testGetSetGlobal() {
    beginTest("getGlobal / setGlobal 跨 C++/Zeta");
    Zeta::VM vm;
    vm.setErrorHandler(silentErrorHandler);
    vm.registerFunction("expect_eq", nativeExpectEq);
    auto module = loadScript(vm, "zeta_global.zt");
    if (!module) return;

    int gIdx = vm.findGlobal(module->name, "g");
    check(gIdx >= 0, "findGlobal g");

    Zeta::Value init = vm.getGlobal(gIdx);
    check(init.type == Zeta::Value::Type::Int && init.intValue == 0, "g 初始为 0");

    vm.setGlobal(gIdx, Zeta::Value(int64_t(42)));
    Zeta::Value updated = vm.getGlobal(gIdx);
    check(updated.type == Zeta::Value::Type::Int && updated.intValue == 42,
          "setGlobal 后 getGlobal 读到 42");

    // The script's main() reads g and asserts it equals 42.
    callMain(vm, *module);
}

} // namespace

int main() {
    testStackOps();
    testInternString();
    testNewObjects();
    testRegisterFunctionCppCall();
    testRegisterNativeClassCppCall();
    testRegisterNativeMethod();
    testGetSetLocal();
    testBorrowedUserDataCpp();
    testAdoptedUserDataCpp();
    testUserDataZeta();
    testTempRoot();
    testRegisterFunctionZetaCall();
    testRegisterNativeClassZetaCall();
    testCppCallZetaFunction();
    testCppCallZetaMethod();
    testGetSetGlobal();

    int total = g_passed + g_failed;
    if (g_failed == 0) {
        std::cout << "cpp interop: all passed (" << g_passed << "/" << total << ")\n";
        return 0;
    }
    std::cout << "cpp interop: " << g_passed << "/" << total << " passed, "
              << g_failed << " failed\n";
    return 1;
}
