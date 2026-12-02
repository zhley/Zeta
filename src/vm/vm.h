#pragma once

#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <memory>
#include <string>
#include <functional>
#include <filesystem>
#include <format>

#include "value.h"

/// Default operand stack size, in KiB.
#define ZETA_DEFAULT_STACK_SIZE 1024
/// Default initial heap size, in KiB.
#define ZETA_DEFAULT_INIT_HEAP_SIZE 1024
/// Default maximum heap size, in KiB. 
#define ZETA_DEFAULT_MAX_HEAP_SIZE (std::numeric_limits<size_t>::max() / 1024)

namespace Zeta {

struct Module;
class RuntimeException;

/**
 * @brief A stack-based bytecode virtual machine.
 *
 * Loads and links modules, executes bytecode, owns the global symbol table and all
 * GC-managed objects, and exposes the interop surface used by C++ host code
 * (registering native functions and classes, exchanging data through the VM stack).
 *
 * @note A VM instance is not thread-safe; every call must be made from one thread.
 * @note Any operation that allocates VM objects or runs bytecode may trigger a garbage
 *       collection, which can move objects and invalidate `Object*` / `T*` pointers
 *       cached in host code.
 * @note Fatal conditions the VM cannot recover from are reported by throwing FatalException.
 */
class VM {
public:
    friend class GC;

    /**
     * @brief Runtime configuration of a VM.
     *
     * Every size must be positive, and init_heap_size must not exceed max_heap_size.
     */
    struct Config {
        size_t stack_size = ZETA_DEFAULT_STACK_SIZE;           ///< Operand stack size, in KiB.
        size_t init_heap_size = ZETA_DEFAULT_INIT_HEAP_SIZE;   ///< Initial heap size, in KiB.
        size_t max_heap_size = ZETA_DEFAULT_MAX_HEAP_SIZE;     ///< Maximum heap size, in KiB; at most ZETA_DEFAULT_MAX_HEAP_SIZE.
        std::vector<std::string> module_search_paths;       ///< Directories searched when resolving module files.
    };

    // Raw representation of the operand stack area.
    struct Stack{
        Value* base;      // Bottom of the stack.
        Value* top;       // Stack top; points to the next free slot.
        size_t capacity;  // Capacity, counted in Values.
    };

    // A call frame.
    //
    // Bytecode frame: locals live in [0..local_count-1] and the operand stack in
    // [local_count..local_count+max_stack_size-1]; the whole frame is allocated at
    // call time.
    //
    // Native frame: routine is nullptr; the local_count arguments occupy base[0..argc-1]
    // (base[0] is `this` for method calls). No operand stack is reserved; push() grows
    // the stack top on demand.
    struct StackFrame{
        Routine* routine; // Function this frame belongs to.
        Value* base;      // Frame base: start of the locals area and of the operand stack area.
        Value* top;       // Operand stack top.
        uint32_t ip;      // Bytecode instruction pointer.
    };

    /**
     * @brief A runtime or VM error reported through ErrorHandler.
     */
    struct Error {
        /// Error category.
        enum class Type {
            // VM errors.
            Module,     ///< Module loading, linking or resolution failure.
            Host,       ///< The host violated a documented interop contract.

            // Runtime errors.
            Type,       ///< Type mismatch or wrong argument count.
            Name,       ///< A name (map key, field or method) was not found.
            Bounds,     ///< Index out of bounds.
            Arithmetic, ///< Arithmetic failure, e.g. division by zero.
            Conversion, ///< Value conversion failure.
            Assertion,  ///< A failed assertion.
            Halt,       ///< The halt instruction terminated the program.
            Other       ///< Any other error.
        };

        Type type; ///< Category of this error.
        std::string module_name; ///< Name of the module where the error occurred.
        uint32_t line;          ///< Line number where the error occurred.
        std::string message;    ///< Error description.

        /// Whether the VM itself raised this error instead of the executed Zeta code.
        bool is_vm_error() const { return type < Type::Type; }

        /// Returns the human readable name of @p type.
        static const char* type_name(Type type) {
            switch (type) {
                case Type::Module:     return "Module";
                case Type::Host:       return "Host";
                case Type::Type:       return "Type";
                case Type::Name:       return "Name";
                case Type::Bounds:     return "Bounds";
                case Type::Arithmetic: return "Arithmetic";
                case Type::Conversion: return "Conversion";
                case Type::Assertion:  return "Assertion";
                case Type::Halt:       return "Halt";
                case Type::Other:      return "Other";
            }
            return "Unknown";
        }
    };

    // Runtime metadata of a module (mapping from compile-time to runtime data).
    struct ModuleInfo{
        struct Sym {
            bool is_mutable : 1; // Whether the global is mutable.
            uint32_t index : 31; // Global index inside the VM.
        };

        std::unordered_map<std::string, Sym> symbol_map; // Global symbol name -> symbol info.
        uint32_t proto_base_index; // Base index of this module's protos in the VM's routine list.

        // Converts a module-local proto index into a VM-level routine index
        // (proto_base_index + proto_index).
        uint32_t get_routine_index(uint32_t proto_index) const {
            return proto_base_index + proto_index;
        }
    };

    /// Callback type used to report errors.
    using ErrorHandler = std::function<void(const Error&)>;

    /**
     * @brief Constructs a VM instance.
     * @param config Runtime configuration; all sizes are expressed in KiB.
     * @param handler Error callback, invoked for every error reported afterwards.
     * @throws FatalException with Type::OutOfMemory if the operand stack or the heap
     *         cannot be allocated.
     */
    VM(const Config& config, ErrorHandler handler);

    /// Constructs a VM with the default configuration and default_error_handler.
    VM() : VM(Config{}, default_error_handler) {}

    /// Destroys the VM, releasing the operand stack and all GC-managed memory.
    ~VM();

    /**
     * @brief Replaces the error handler.
     * @param handler New callback, invoked for every error reported by the VM.
     */
    void set_error_handler(const ErrorHandler& handler) { error_handler_ = handler; }

    // TODO: 加入卸载模块的支持

    /**
     * @brief Loads a compiled module and, recursively, the modules it imports.
     *
     * All modules loaded by the same VM share its runtime state, and a given module is
     * loaded at most once: loading an already loaded module succeeds immediately.
     * External symbols are resolved against the global symbols of the modules listed in
     * Module::imports (plus the native symbols registered with module name "").
     *
     * @param module Compile-time module object, typically produced by compile_module()
     *        or deserialize_module().
     * @return true on success; on failure the error has already been reported through
     *         the error handler and the module is not recorded as loaded.
     * @note The VM does not keep @p module alive: the caller only has to keep it valid
     *       until this call returns.
     * @note Runs module initialization bytecode and may therefore trigger a garbage
     *       collection.
     */
    bool load_module(const Module* module);

    /**
     * @brief Resolves a module name to a file on disk.
     * @details Candidates are probed in this order: the directory containing @p base_path
     *          (when given), @p module_name taken as an absolute path or as a path relative
     *          to the working directory, and finally every directory of
     *          Config::module_search_paths. In each directory both the bytecode file and
     *          the source file are probed, and the bytecode file wins when both exist.
     * @param module_name Module name, e.g. "math" or "lib/zeta/math"; it must not carry a
     *        file extension, otherwise the extension is appended twice.
     * @param base_path Optional base path used as the starting point of the search.
     * @return The resolved file path together with its kind (true for a source file, false
     *         for a bytecode file); the path is empty when nothing was found.
     */
    std::pair<std::filesystem::path, bool> search_module_file(const std::string& module_name, const std::filesystem::path& base_path = std::filesystem::path());

    // NOTE: Notes on the C++/Zeta interop surface. See tests/cpp/ for worked examples.
    // - C++ and Zeta exchange data exclusively through the VM stack.
    // - Do not cache a value of object type in a `Value` variable unless no GC can run
    //   during its lifetime; otherwise the pointer it holds may dangle. Safe alternatives:
    //      For a Zeta global, cache its index and access it with get_global / set_global.
    //      For a value living on the Zeta stack, cache the Value* pointing at its slot,
    //      taking care of the slot's lifetime so the pointer does not dangle.
    //      For a Zeta temporary root, the Value* returned when the root is created can be
    //      cached safely for as long as the root lives.
    // - Native and bytecode functions share the same frame model:
    //      A native function runs on its own frame. The VM allocates a native frame, stores
    //      the arguments in its locals area, then calls the native function. After it
    //      returns, the VM pops the return value and destroys the frame.
    //      A native frame also has a locals area and an operand stack area:
    //          The locals area holds the arguments, is sized to the argument count, and is
    //          accessed through get_local / set_local.
    //          The operand stack area starts empty, grows on demand, and is accessed through
    //          push / pop / peek.
    //      A function must push exactly one return value before returning.
    //      Argument counts must be validated inside the function body; although the Zeta
    //      language has no overloading, a native function may still dispatch on argc.
    // - For a native method, argc counts the actual number of arguments including `this`,
    //   i.e. the number of declared parameters plus one.
    //      For example: inst.say(x, y, z) -> argc = 4; get_local(0) is inst and
    //      get_local(1..3) are x, y and z; pop() yields inst, z, y, x in that order.
    // - When calling a Zeta method from C++, push the arguments first and the instance
    //   last, then invoke call_method.
    // - IMPORTANT: every call always pushes exactly one return value, including a function
    //   that returns nothing (such a function returns Null). After call(), call_method() or a
    //   call that reaches a native function/builtin, always pop the return value before
    //   continuing; forgetting it leaves a stale value on the operand stack of the frame,
    //   breaks the stack balance and corrupts the results of the following operations.

    /**
     * @brief Registers a native function as a global symbol.
     * @param name Global symbol name; it is interned.
     * @param func Native function pointer.
     * @return Global index of the symbol, to be used with get_global.
     * @note The symbol is registered without a module name, so it resolves both through
     *       find_global("", name) and through imports that do not name a module.
     */
    int register_native_function(const std::string& name, NativeFunction func);

    /**
     * @brief Attaches a native function as a method of an existing Class.
     * @param method_name Method name; it is interned.
     * @param method Native function pointer, called with argc = number of arguments + 1
     *        (`this` included); it must push exactly one return value.
     * @note The Class to extend must be on top of the stack; this function pops it.
     *       If the top of the stack is not a Class, an error is reported and the value
     *       is discarded.
     */
    void register_native_method(const std::string& method_name, NativeFunction method);

    /**
     * @brief Registers a native type (NativeClass) and takes ownership of it.
     * @param native_type Native type instance; its name is used as the global symbol name.
     * @return Global index of the symbol, to be used with get_global.
     * @note The VM keeps the NativeClass alive for its whole lifetime.
     */
    int register_native_class(std::unique_ptr<NativeClass> native_type);

    /**
     * @brief Pushes a value onto the operand stack of the current frame, growing it if needed.
     * @param val Value to push.
     * @return Pointer to the slot holding the pushed value; it can be used to overwrite
     *         the value in place and stays valid until the slot is popped.
     * @throws FatalException with Type::StackOverflow when the stack runs out of space.
     */
    Value* push(Value val);

    /**
     * @brief Pops the top value of the current frame's operand stack.
     * @return The popped value.
     * @note The caller must guarantee that the stack is non-empty; over-popping breaks
     *       the stack structure.
     */
    Value pop();

    /**
     * @brief Pops @p count values from the current frame's operand stack.
     * @param count Number of values to drop.
     * @note The caller must guarantee that count does not exceed the number of values
     *       owned by the current frame.
     */
    void pop(int count);

    /**
     * @brief Returns a pointer to the value @p offset slots below the stack top, without
     *        popping it.
     * @param offset Offset relative to the stack top; must be <= -1 (-1 is the top element,
     *        -2 the element below it, and so on).
     * @return Pointer to the requested slot.
     * @note Accessing a slot that does not belong to the current frame is undefined
     *       behaviour, so offset must not be too small.
     */
    Value* peek(int offset);

    /**
     * @brief Reads the value of local slot @p index in the current frame.
     * @param index Local slot index; in a native frame it is the index of the argument.
     * @return The value stored in the slot.
     * @note No bounds checking is performed; an out-of-range index is undefined behaviour.
     */
    Value get_local(uint32_t index);

    /**
     * @brief Writes the local slot @p index in the current frame.
     * @param index Local slot index.
     * @param val Value to write.
     * @note No bounds checking is performed; an out-of-range index is undefined behaviour.
     */
    void set_local(uint32_t index, Value val);

    /**
     * @brief Looks up a global symbol index by module name and symbol name.
     * @param module_name Module name; when empty, only the native symbols registered on
     *        this VM are searched.
     * @param global_name Global symbol name.
     * @return Global index, or -1 when the symbol is not found.
     */
    int find_global(const std::string& module_name, const std::string& global_name);

    /**
     * @brief Reads a global variable by index.
     * @param index Global index.
     * @return The value of the global; if the index is out of range an error is reported
     *         and an error value is returned.
     */
    Value get_global(uint32_t index);

    /**
     * @brief Writes a global variable by index.
     * @param index Global index.
     * @param val Value to write.
     * @note If the index is out of range an error is reported and nothing is written.
     */
    void set_global(uint32_t index, Value val);

    /**
     * @brief Calls the function value on top of the current frame's operand stack.
     *
     * Calling convention: push the arguments in order, then push the function value; this
     * function pops the function value and performs the call. The return value is pushed
     * onto the stack. Both native functions and Zeta functions are supported.
     *
     * @param argc Number of arguments.
     * @note If the call fails (the value is not a function, or argc does not match its
     *       arity), an error is reported and an error value is pushed instead of a return
     *       value; the argument slots are not guaranteed to be popped in that case.
     * @note Runs bytecode and may therefore trigger a garbage collection.
     */
    void call(int argc);

    /**
     * @brief Calls a method of the instance object on top of the current frame's stack.
     *
     * Calling convention: push the arguments in order, then push the instance (the stack
     * top). The method is looked up along the class hierarchy, and both native methods and
     * Zeta methods are supported. The return value is pushed onto the stack.
     *
     * @param method_name Method name; it is interned.
     * @param argc Number of arguments, excluding the receiver.
     * @note If the top of the stack is neither an Instance nor a UserData, or the method is
     *       not found, an error is reported and an error value is pushed instead.
     * @note Runs bytecode and may therefore trigger a garbage collection.
     */
    void call_method(const std::string& method_name, int argc);

    /**
     * @brief Calls a method of the object on top of the stack, taking an interned name.
     * @param method_name Interned method name, typically obtained from intern_string().
     * @param argc Number of arguments, excluding the receiver.
     * @note Prefer this overload in hot paths to avoid interning the name on every call.
     * @note Same failure and GC behaviour as the std::string overload.
     */
    void call_method(String* method_name, int argc);

    /**
     * @brief Creates an instance from the Class value on top of the stack.
     *
     * The Class value is popped and, when the class defines `_init`, that constructor is
     * called with @p argc arguments. The new instance is pushed onto the stack.
     * Native classes are supported as well: for a NativeClass value the payload is created
     * through NativeClass::create() and wrapped in an adopted UserData.
     *
     * @param argc Number of arguments passed to the constructor.
     * @note If the top of the stack is neither a Class nor a NativeClass, an error is
     *       reported and an error value is pushed.
     * @note May trigger a garbage collection.
     */
    void new_instance(int argc);

    /**
     * @brief Creates an empty array and pushes it onto the current frame's stack.
     * @note May trigger a garbage collection.
     */
    void new_array();

    /**
     * @brief Creates an array of @p size elements and pushes it onto the current frame's
     *        stack.
     * @param size Number of elements; all of them are initialized to Null.
     * @note May trigger a garbage collection.
     */
    void new_array(int size);

    /**
     * @brief Creates an empty Map and pushes it onto the current frame's stack.
     * @note May trigger a garbage collection.
     */
    void new_map();

    /**
     * @brief Creates a string object (StrObj) and pushes it onto the current frame's stack.
     * @param str String content; it is copied, so the buffer does not need to outlive the call.
     * @note May trigger a garbage collection.
     */
    void new_str_obj(std::string_view str);

    /**
     * @brief Wraps a host-owned pointer in a borrowed UserData and pushes it.
     *
     * The NativeClass value describing the data must be pushed first; this function pops it
     * and pushes the new UserData wrapping @p data.
     *
     * @param data Host pointer; it must not be null, stays owned by the host, and is never
     *        destroyed by the GC.
     * @note If the popped value is not a NativeClass, an error is reported and
     *       an error value is pushed.
     * @note May trigger a garbage collection.
     */
    void borrow_user_data(void* data);

    /**
     * @brief Pops the top value and keeps it as a temporary GC root.
     *
     * Temporary roots protect values that are referenced only from C++ code from being
     * collected; they are kept alive until released with pop_temp_root().
     *
     * @return Pointer to the rooted value; it stays valid until the root is popped and can
     *         be read again after a collection to obtain the up-to-date object pointer.
     */
    Value* push_temp_root();

    /**
     * @brief Releases a temporary GC root.
     * @param val Pointer returned by push_temp_root(); passing any other pointer reports
     *        an error.
     */
    void pop_temp_root(Value* val);

    /**
     * @brief Interns @p str and returns the corresponding immutable String.
     *
     * Interned strings live outside the GC heap, are deduplicated by content, and are
     * shared by all VM instances for the lifetime of the process.
     *
     * @param str String content.
     * @return Pointer to the interned string; equal contents always yield the same pointer.
     */
    static String* intern_string(std::string_view str) {
        return string_table_.intern(str);
    }

    /**
     * @brief Interns the content of a string object.
     * @param str_obj String object to intern.
     * @return Pointer to the interned string.
     */
    static String* intern_string(StrObj* str_obj) {
        return intern_string(std::string_view(str_obj->data(), str_obj->length()));
    }

    /**
     * @brief Returns the semantic type name of a value.
     *
     * Internal representations are collapsed to the language-level type: String and StrObj
     * give "String", Function and NativeFunc give "Function", Class and NativeClass give
     * "Class", and Instance, Iterator and UserData give "Instance".
     *
     * @param val Value to inspect.
     * @return Interned type name.
     */
    static String* type_name(const Value& val);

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

    // Imports a module; a module that was already loaded successfully returns true at once.
    // Returns whether the import succeeded; on failure the module is not recorded as loaded.
    bool import_module(const Module* module);

    // Imports the module stored at `path` and returns whether the import succeeded.
    bool import_module(const std::filesystem::path& path, bool is_src_file);

    // Actual implementation of import_module(); returns false on failure and does not roll
    // back the modules recorded so far.
    bool import_module_impl(const Module* module);
    
    void execute();

    void push_frame(Routine* routine);
    void push_native_frame(uint32_t local_count);
    void pop_frame();

    void report_error(const std::string& message, Error::Type type) {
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

    void unwind_runtime_error(const RuntimeException& error, size_t depth, Value* top);

    static void default_error_handler(const Error& error) {
        if (error.is_vm_error()) {
            std::cout << std::format("[VM][{} Error]: {}\n", Error::type_name(error.type), error.message);
        } else {
            std::cout << std::format("[RT][{} Error][line {} in {}]: {}\n", Error::type_name(error.type), error.line, error.module_name, error.message);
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

public:
    // internal use only
    class StringTable {
        #define ZETA_PRE_STRING_LIST(X) \
            X(_init) \
            X(_iter) \
            X(_next) \
            X(_equals) \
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
            X(null) \
            X(End)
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

    #define ZETA_STRING(str) VM::string_table_.get_pre_interned(VM::StringTable::GET_PRE_INDEX(str))
};

/**
 * @brief Base class of every exception the VM throws.
 */
class VMException : public std::exception {
public:
    virtual ~VMException() = default;
};

/**
 * @brief A fatal error that the VM itself cannot recover from.
 *
 * Thrown when the operand or call stack overflows, when the heap exceeds the configured
 * maximum size, when memory allocation fails, or when the bytecode is corrupted. It is
 * never caught by the VM: it unwinds all the way to the host. Host code that drives the VM
 * should catch it around the entry points that run bytecode or allocate objects if you want
 * to prevent the entire program from crashing. Once it is thrown the state of the VM is no
 * longer usable and the instance should be discarded.
 *
 * @note Errors the VM recovers from are never thrown to the host: either they are delivered
 *       to the error handler registered on the VM (see VM::set_error_handler()), or, when
 *       raised by executed code, they travel as RuntimeException and are converted into
 *       such a report before the API call returns.
 */
class FatalException : public VMException {
public:
    /**
     * @brief Category of a fatal error.
     */
    enum class Type { 
        StackOverflow,      ///< Operand or call stack overflow.
        HeapLimitExceeded,  ///< Heap usage exceeded the configured maximum.
        OutOfMemory         ///< Memory allocation failed.
    };

    /**
     * @brief Constructs an exception for the given error category.
     * @param type Category of the error.
     */
    explicit FatalException(Type type) : type_(type) {}

    /**
     * @brief Returns a human readable description of the error.
     * @return Null terminated static description string.
     */
    const char* what() const noexcept override {
        switch(type_) {
            case Type::StackOverflow:     return "Fatal: Stack overflow";
            case Type::HeapLimitExceeded: return "Fatal: Heap limit exceeded";
            case Type::OutOfMemory:       return "Fatal: Out of memory";
            default:                      return "Fatal: Unknown error";
        }
    }

    /**
     * @brief Returns the category of the error.
     * @return Category of the error.
     */
    Type type() const noexcept { return this->type_; }

private:
    Type type_;
};

/**
 * @brief An error raised by executing Zeta code or a host function.
 *
 * Only execute(), i.e. the bytecode interpreter, and host functions invoked by it may throw
 * this exception; the API entry points (call, call_method, new_instance) catch it, report it
 * through the error handler, restore the stack and produce an error value as the result.
 * It never reaches the host.
 *
 * @note The category is always a runtime one (Error::Type::Type and above).
 */
class RuntimeException : public VMException {
public:
    /**
     * @brief Constructs a runtime exception.
     * @param type Error category; must be a runtime category.
     * @param message Error description.
     */
    RuntimeException(VM::Error::Type type, std::string message)
        : type_(type), message_(std::move(message)) {
        assert(type >= VM::Error::Type::Type);
    }

    VM::Error::Type type() const { return type_; }

    const std::string& msg() const { return message_; }

private:
    VM::Error::Type type_; ///< Category of this error.
    std::string message_;  ///< Error description.
};

}
