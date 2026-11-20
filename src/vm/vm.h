#pragma once

#include <cstdint>
#include <iostream>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <memory>
#include <string>
#include <functional>
#include <filesystem>
#include <format>

#include "value.h"
#include "gc.h"

/// 默认操作数栈大小（单位：KiB）
#define ZETA_DEFAULT_STACK_SIZE 1024
/// 默认初始堆大小（单位：KiB）
#define ZETA_DEFAULT_INIT_HEAP_SIZE 1024
/// 默认最大堆大小（单位：KiB），-1 表示无限制
#define ZETA_DEFAULT_MAX_HEAP_SIZE -1

namespace Zeta {

struct Module;

/**
 * @brief 栈式字节码虚拟机。
 *
 * 负责加载与链接模块、执行字节码、管理全局符号表和 GC 托管对象，
 * 并提供与 C++ 宿主代码互操作的接口（注册原生函数/类、通过 VM 栈交换数据）。
 */
class VM {
public:
    friend class GC;

    /**
     * @brief VM 运行时配置。
     */
    struct Config{
        int stack_size;                              ///< 操作数栈大小（单位：KiB）
        int init_heap_size;                           ///< 初始堆大小（单位：KiB）
        int max_heap_size;                            ///< 最大堆大小（单位：KiB），-1 表示无限制
        std::vector<std::string> module_search_paths; ///< 模块搜索路径列表
    };

    /**
     * @brief 栈区的底层表示。
     */
    struct Stack{
        Value* base;    ///< 栈底指针
        Value* top;     ///< 栈顶指针（指向下一个可用槽位）
        int capacity;   ///< 栈容量（以 Value 个数计）
    };

    /**
     * @brief 函数调用栈帧。
     *
     * 字节码帧：局部变量在 [0..local_count-1]，操作数栈在 [local_count..local_count+max_stack_size-1]；
     * 调用时一次性分配好整个栈帧。
     *
     * 原生帧：routine 为 nullptr；local_count 个实参在 base[0..argc-1]
     * （方法调用时 base[0] 为 this）。不预留操作数栈，通过 push() 可按需扩展栈顶。
     */
    struct StackFrame{
        Routine* routine; ///< 当前帧对应的函数
        Value* base;      ///< 帧基址：局部变量区与操作数栈区的起始
        Value* top;       ///< 操作数栈顶指针
        uint32_t ip;      ///< 字节码指令指针
    };

    /**
     * @brief 运行时/VM 错误信息。
     */
    struct Error{ 
        /// 错误类别：RuntimeError 为运行时错误，VMError 为 VM 内部错误。
        enum Type{ RuntimeError, VMError } type; ///< 错误类型
        std::string module_name; ///< 出错模块名
        uint32_t line;          ///< 出错行号
        std::string message;    ///< 错误描述信息
    };

    /**
     * @brief 模块的运行时元信息（编译期数据到运行时数据的映射）。
     */
    struct ModuleInfo{
        struct Sym {
            bool is_mutable : 1; ///< 是否可变
            uint32_t index : 31; ///< 全局索引
        };

        std::unordered_map<std::string, Sym> symbol_map; ///< 全局符号名 → 符号信息
        uint32_t proto_base_index; ///< 该模块各 proto 在 VM 的 routines 列表中的基索引

        /**
         * @brief 将模块内的 proto 索引转换为 VM 级的 routine 索引。
         * @param proto_index 模块内的 proto 索引
         * @return VM 级 routine 索引（proto_base_index + proto_index）
         */
        uint32_t get_routine_index(uint32_t proto_index) const {
            return proto_base_index + proto_index;
        }
    };

    /// 错误处理器回调类型。
    using ErrorHandler = std::function<void(const Error&)>;

    /**
     * @brief 构造 VM 实例。
     * @param config 运行时配置
     * @param handler 错误处理器回调，默认使用 default_error_handler
     */
    VM(Config config = {ZETA_DEFAULT_STACK_SIZE, ZETA_DEFAULT_INIT_HEAP_SIZE, ZETA_DEFAULT_MAX_HEAP_SIZE, {}}, ErrorHandler handler = default_error_handler);

    /// 析构函数，释放操作数栈等资源。
    ~VM();

    /**
     * @brief 设置错误处理器。
     * @param handler 新的错误处理器回调
     */
    void set_error_handler(const ErrorHandler& handler) { error_handler_ = handler; }

    // TODO: 加入卸载模块的支持

    /**
     * @brief 加载一个已编译的模块，并递归加载其 imports 依赖。
     * @param module 编译期模块对象
     * @return 是否加载成功；失败时已通过错误处理器报告错误
     * @note VM 不会保存 module，调用者确保 module 在该函数返回前有效即可。
     */
    bool load_module(const Module* module);

    /**
     * @brief 搜索模块文件。
     * @details 依次从 base_path 所在目录、绝对目录或相对工作目录、module_search_paths 的目录中查找字节码文件和源文件，二者同时存在时优先选择字节码文件。
     * @param module_name 模块名
     * @param base_path 基础路径（可选，默认为空），优先从该路径所在目录查找模块文件
     * @return 模块文件路径及其类型（true 表示源文件，false 表示字节码文件）；未找到时返回空路径
     */
    std::pair<std::filesystem::path, bool> search_module_file(const std::string& module_name, const std::filesystem::path& base_path = std::filesystem::path());

    // NOTE: 以下是对 C++ 和 Zeta 交互接口的一些说明. 具体使用示例可参看 tests/cpp/
    // - C++ 和 Zeta 通过 VM 栈进行数据交换.
    // - 编写 C++ 端代码时, 对于对象类型的值, 不要缓存在 Value 类型的变量中, 除非确信其生命周期内不会触发 GC, 否则内部指针可能会失效. 替代的缓存方案:
    //      对于 Zeta 全局变量, 可以安全地缓存其索引(index), 然后通过 get_global 和 set_global 来访问.
    //      对于 Zeta 栈上的变量, 可以缓存指向它的 Value 指针(Value*), 需要注意变量的生命周期, 避免变成悬空指针.
    //      对于 Zeta 临时根, 指向它的 Value* 也可以在其生命周期内安全地缓存.
    // - 原生函数与字节码函数共用调用栈帧模型: 
    //      原生函数拥有独立的栈帧空间. 调用时, VM 会分配原生帧, 并将实参存入局部变量区, 然后调用原生函数. 原生函数返回后, VM 会将栈顶返回值取出后销毁该帧.
    //      原生帧也分为局部变量区和操作数栈区: 
    //          局部变量区存放的是实参, 大小固定为参数个数, 通过 get_local/set_local 访问.
    //          操作数栈区初始大小为 0, 动态扩展, 通过 push/pop/peek 访问.
    //      函数返回前必须恰好压入一个返回值.
    //      函数体内需要进行参数个数校验; 虽然 Zeta 语法不支持重载, 原生函数仍可通过参数个数分发不同实现.
    // - 方法是原生函数时, argc = 实际传参个数 (含 this), 即 形参个数 + 1.
    //      比如: inst.say(x, y, z) → argc = 4; get_local(0) 为 inst, get_local(1..3) 依次为 x, y, z;
    //      若用 pop(), 则依次得到 inst, z, y, x.
    // - C++ 调用 Zeta 方法, 参数准备时, 先依次压入参数, 最后压入实例对象, 然后调用 call_method.

    /**
     * @brief 注册一个原生函数为全局符号。
     * @param name 全局符号名
     * @param func 原生函数指针
     * @return 该符号的全局索引
     */
    int register_native_function(const std::string& name, NativeFunction func);

    /**
     * @brief 为一个已存在的 Class 挂载原生方法。
     * @param method_name 方法名
     * @param method 原生函数指针
     * @note 调用前必须先把目标 Class 值压入栈顶, 本函数会弹出它; 栈顶不是 Class 时报告错误。
     */
    void register_native_method(const std::string& method_name, NativeFunction method);

    /**
     * @brief 注册一个原生类型(NativeClass), 并移交所有权。
     * @param native_type 原生类型实例, 其名字用作全局符号名
     * @return 该符号的全局索引
     */
    int register_native_class(std::unique_ptr<NativeClass> native_type);

    /**
     * @brief 将值压入当前帧的操作数栈，必要时扩展栈顶。
     * @param val 要压入的值
     * @return 指向新压入元素所在槽位的指针
     */
    Value* push(Value val);

    /**
     * @brief 弹出当前帧操作数栈顶的值。
     * @return 弹出的值
     * @note 调用方需保证栈非空，弹出过头会破坏栈结构。
     */
    Value pop();

    /**
     * @brief 从当前帧操作数栈顶弹出指定个数的值。
     * @param count 弹出的元素个数
     */
    void pop(int count);

    /**
     * @brief 查看当前帧操作数栈中相对栈顶偏移 offset 处的值（不弹出）。
     * @param offset 偏移量，必须 <= -1（-1 为栈顶元素，-2 为次顶元素，依此类推）
     * @return 指向该槽位的指针
     * @note 访问不属于自己的槽位是未定义行为，offset 不可过小。
     */
    Value* peek(int offset);

    /**
     * @brief 读取当前帧局部变量槽 index 的值。
     * @param index 局部变量下标（原生帧中即第 index 个实参）
     * @note 不做越界检查，越界为未定义行为。
     */
    Value get_local(uint32_t index);

    /**
     * @brief 写入当前帧局部变量槽 index。
     * @param index 局部变量下标
     * @param val 要写入的值
     * @note 不做越界检查，越界为未定义行为。
     */
    void set_local(uint32_t index, Value val);

    /**
     * @brief 按模块名和符号名查找全局符号索引。
     * @param module_name 模块名；为空时在已注册的原生符号中查找
     * @param global_name 全局符号名
     * @return 全局索引；未找到时返回 -1
     */
    int find_global(const std::string& module_name, const std::string& global_name);

    /**
     * @brief 按索引读取全局变量值。
     * @param index 全局索引
     * @return 全局变量值；索引越界时报告错误并返回 Value::kError
     */
    Value get_global(uint32_t index);

    /**
     * @brief 按索引写入全局变量值。
     * @param index 全局索引
     * @param val 要写入的值
     */
    void set_global(uint32_t index, Value val);

    /**
     * @brief 调用当前帧栈顶的函数值。
     *
     * 调用约定：栈上先依次压入实参，最后压入函数值；本函数弹出函数值并调用。
     * 返回值压入栈顶。
     * 支持原生函数与 Zeta 函数两种类型。
     *
     * @param argc 实参个数
     */
    void call(int argc);

    /**
     * @brief 调用当前帧栈顶实例对象的方法。
     *
     * 调用约定：先依次压入实参，最后压入实例对象（栈顶为实例）。
     * 返回值压入栈顶。
     *
     * @param method_name 方法名
     * @param argc 实参个数
     */
    void call_method(const std::string& method_name, int argc);

    /**
     * @brief 调用当前帧栈顶对象的方法（驻留字符串版本）。
     * @param method_name 已驻留的方法名字符串
     * @param argc 实参个数
     */
    void call_method(String* method_name, int argc);

    /**
     * @brief 以当前帧栈顶的 Class 为模板创建实例，若定义了 _init 则调用构造函数，创建好的实例压入栈顶。
     * @param argc 传给构造函数的实参个数
     */
    void new_instance(int argc);

    /**
     * @brief 创建一个空数组并压入当前帧栈顶。
     */
    void new_array();

    /**
     * @brief 创建一个指定大小的数组并压入当前帧栈顶。
     * @param size 数组大小
     */
    void new_array(int size);

    /**
     * @brief 创建一个空 Map 并压入当前帧栈顶。
     */
    void new_map();

    /**
     * @brief 创建一个字符串对象（StrObj）并压入当前帧栈顶。
     * @param str 字符串内容
     */
    void new_str_obj(std::string_view str);

    /**
     * @brief 用一个宿主拥有的指针创建 UserData (borrowed) 并压入当前帧栈顶。
     * @param data 宿主指针, 不可为空; 其生命周期由宿主管理, GC 不会销毁它
     * @note 调用前必须先把该指针所属的 NativeClass 值压入栈顶, 本函数会弹出它。
     * @note 内部可能触发 GC。
     */
    void borrow_user_data(void* data);

    /**
     * @brief 弹出栈顶值并将其作为临时 GC 根保存，防止其被垃圾回收。
     * @return 指向该临时根所存值的指针
     */
    Value* push_temp_root();

    /**
     * @brief 移除一个临时 GC 根。
     * @param val 由 push_temp_root 返回的指针
     */
    void pop_temp_root(Value* val);

    /**
     * @brief 将错误报告给当前错误处理器。
     * @param message 错误描述
     * @param type 错误类型，默认 RuntimeError
     * @note 外部调用只有能力报告运行时错误，第二个参数一般不需要传入。
     */
    void report_error(const std::string& message, Error::Type type = Error::Type::RuntimeError) {
        StackFrame* frame = cur_frame_;
        assert(stack_frames_.size() > 0);
        while (frame > stack_frames_.data() && !frame->routine) --frame;
        if (frame->routine) {
            uint32_t line = get_line(frame->routine, frame->ip - 1);
            error_handler_({type, frame->routine->module_name, line, message});
        } else {
            error_handler_({type, "<MainFrame>", 0, message});
        }
    }

    /**
     * @brief 将字符串驻留（interning），返回驻留的不可变 String。
     * @param str 字符串内容
     * @return 驻留字符串指针
     */
    static String* intern_string(std::string_view str) {
        return string_table_.intern(str);
    }

    /**
     * @brief 将 StrObj 的内容驻留为不可变 String。
     * @param str_obj 字符串对象
     * @return 驻留字符串指针
     */
    static String* intern_string(StrObj* str_obj) {
        return intern_string(std::string_view(str_obj->data(), str_obj->length()));
    }

    static String* type_name(Value val);

private:
    Config config_;
    ErrorHandler error_handler_;
    // memory
    Stack stack_;
    std::vector<Value> global_;
    std::vector<std::unique_ptr<NativeClass>> native_classes_;
    std::unique_ptr<GC> gc_; // manage heap memory

    std::vector<StackFrame> stack_frames_;
    std::unordered_map<std::string, ModuleInfo> loaded_modules_; // module name -> module info
    std::unordered_map<std::string, ModuleInfo::Sym> registered_syms_;
    std::vector<std::unique_ptr<Routine>> routines_; // [module1.protos[0], module1.protos[1], ..., module2.protos[0], ...]
    std::vector<std::unique_ptr<Value>> temp_roots_;

    StackFrame* cur_frame_ = nullptr;

    /**
     * @brief 导入模块，已成功加载过的模块直接返回 true。
     * @return 是否导入成功；失败时模块不会被记录为已加载
     */
    bool import_module(const Module* module);

    /**
     * @brief 导入路径对应的模块，返回是否导入成功。
     */
    bool import_module(const std::filesystem::path& path, bool is_src_file);

    /// import_module 的实际实现，失败时返回 false 且不清理已加载记录。
    bool import_module_impl(const Module* module);
    
    void execute();

    void push_frame(Routine* routine);
    void push_native_frame(uint32_t local_count);
    void pop_frame();

    static void default_error_handler(const Error& error) {
        if (error.type == Error::RuntimeError) {
            std::cout << std::format("[Runtime Error][line {} in {}]: {}\n", error.line, error.module_name, error.message);
        } else {
            std::cout << std::format("[VM Error]: {}\n", error.message);
        }
    }

    static uint32_t get_line(const Routine* routine, uint32_t ip) {
        if (routine->line_info.empty()) return 0;
        int left = 0, right = routine->line_info.size();
        while (left < right) {
            int mid = left + (right - left) / 2;
            if (routine->line_info[mid].first > ip) {
                right = mid;
            } else {
                left = mid + 1;
            }
        }
        return left > 0 ? routine->line_info[left - 1].second : 0;
    }

    class StringTable {
        #define ZETA_PRE_STRING_LIST(X) \
            X(_iter) \
            X(_next) \
            X(_equals) \
            X(_init) \
            X(size) \
            X(add) \
            X(len) \
            X(Null) \
            X(Int) \
            X(Float) \
            X(Bool) \
            X(String) \
            X(Object) \
            X(Error) \
            X(Array) \
            X(Map) \
            X(Function) \
            X(Class) \
            X(Instance) \
            X(true) \
            X(false) \
            X(null)
        #define ZETA_X1(name) String(#name),
        #define ZETA_X2(name) IDX_##name,
        #define ZETA_X3(name) if (str == #name) return static_cast<int>(Index::IDX_##name);
        
    public:
        enum class Index {
            ZETA_PRE_STRING_LIST(ZETA_X2)
            COUNT
        };

        inline static constexpr int kPreCount = static_cast<int>(Index::COUNT);

        StringTable() {
            for (auto& str : pre_interned_) {
                table_.emplace(str.data(), &str);
            }
        }

        ~StringTable() {
            for (auto& pair : table_) {
                if (pair.second >= pre_interned_ && pair.second < pre_interned_ + kPreCount) {
                    continue;
                }
                delete pair.second;
            }
        }

        String* intern(std::string_view str) {
            auto it = table_.find(str);
            if (it != table_.end()) {
                return it->second;
            }
            String* new_str = new String(str.data(), str.length());
            table_.emplace(std::string(str), new_str);
            return new_str;
        }

        String* get_pre_interned(int index) {
            assert(index >= 0 && index < kPreCount);
            return &pre_interned_[index];
        }

        inline static consteval int GET_PRE_INDEX(std::string_view str) {
            int i = -1;
            ZETA_PRE_STRING_LIST(ZETA_X3)
            throw "Invalid pre-interned string";
        }

        // for switch dispatch
        int get_pre_index(String* str) {
            return static_cast<int>(str - pre_interned_);
        }

    private:
        struct StringHash {
            using is_transparent = void;
            size_t operator()(std::string_view sv) const noexcept {
                return std::hash<std::string_view>{}(sv);
            }
        };
        struct StringEq {
            using is_transparent = void;
            bool operator()(std::string_view a, std::string_view b) const noexcept {
                return a == b;
            }
        };
        
        std::unordered_map<std::string, String*, StringHash, StringEq> table_;
        String pre_interned_[kPreCount] = { ZETA_PRE_STRING_LIST(ZETA_X1) };

        #undef ZETA_X3
        #undef ZETA_X2
        #undef ZETA_X1
        #undef ZETA_PRE_STRING_LIST
    };

    static StringTable string_table_;
};

/**
 * @brief VM 自身无法处理的严重错误，抛出该异常供 VM 使用者捕获处理。
 */
class VMException : public std::exception {
public:
    /**
     * @brief 严重错误类型。
     */
    enum class Type { 
        StackOverflow,      ///< 栈溢出
        HeapLimitExceeded,  ///< 堆大小超过最大堆限制
        OutOfMemory         ///< 内存耗尽
    };

    /**
     * @brief 构造 VM 异常。
     * @param type 错误类型
     */
    explicit VMException(Type type) : type_(type) {}

    /**
     * @brief 返回错误描述文本。
     * @return 以空字符结尾的错误描述字符串
     */
    const char* what() const noexcept override {
        switch(type_) {
            case Type::StackOverflow:       return "VMException: Stack overflow";
            case Type::HeapLimitExceeded:   return "VMException: Heap limit exceeded";
            case Type::OutOfMemory:         return "VMException: Out of memory";
            default:                        return "VMException: Unknown error";
        }
    }

    /**
     * @brief 返回错误类型。
     * @return 错误类型
     */
    Type type() const noexcept { return this->type_; }

private:
    Type type_;
};

}
