#pragma once

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vector>
#include <string>

#include "utils.h"

namespace Zeta {

class Object;
class String;
class NativeClass;
class GC;
struct Routine;
class Array;
class Map;
class Class;
class Instance;
class Iterator;
class StrObj;
class UserData;
struct Value;
class VM;

/// Signature of a function callable from Zeta code.
/// Report errors by throwing RuntimeException; the VM will catch it.
using NativeFunction = void(*)(VM* vm, int argc);

// TODO: 标出哪些操作会触发 GC.

// NOTE: In a well-formed program the payload of a Value is always valid, never a null
// pointer; the empty value is always represented by Null.
// 16 Bytes
/**
 * @brief A dynamically typed Zeta value.
 *
 * A Value is a tagged union: `type` selects the active member of the 8-byte `val` union.
 * Non-GC values (Null, Int, Float, Bool, String, Function, NativeFunc, NativeClass, Error)
 * live entirely inside the Value; GC values (Array, Map, Class, Instance, Iterator, StrObj,
 * UserData) hold a pointer into the VM heap.
 *
 * @note A Value does not keep the object it points to alive by itself. Unless the value is
 *       reachable from a root (the VM stack, a global, or a temporary root), a garbage
 *       collection may move its object and leave the stored pointer dangling.
 */
struct Value {
    /// The null value.
    static const Value kNull;

    // NOTE: The type tag and the payload correspond one to one; 0x00 - 0x0F are non-GC
    // values, 0x10 and above are GC objects (see is_object()).
    enum class Type : uint8_t {
        Null = 0x00,
        Int,
        Float,
        Bool,
        String, // interned string
        Function,
        NativeFunc,
        NativeClass,
        Error,
        Array = 0x10,
        Map,
        Class,
        Instance, 
        Iterator,
        StrObj,
        UserData
    } type = Type::Null;
    union {
        int64_t int_v;
        double float_v;
        uint64_t bool_v;
        String* string_v;
        Routine* func_v;
        NativeFunction native_func_v;
        NativeClass* native_class_v;
        String* error_v;
        Array* array_v;
        Map* map_v;
        Class* class_v;
        Instance* instance_v;
        Iterator* iterator_v;
        StrObj* str_obj_v;
        UserData* user_data_v;
        Object* object_v;
        uint64_t val;
    }; // NOTE: every member must fill 8 bytes.

    // Constructors, one per payload type; the tag is deduced from the parameter type.
    explicit Value() : type(Type::Null), val(0) {}
    explicit Value(int64_t i) : type(Type::Int), int_v(i) {}
    explicit Value(double f) : type(Type::Float), float_v(f) {}
    explicit Value(bool b) : type(Type::Bool), bool_v(b) {}
    explicit Value(String* str) : type(Type::String), string_v(str) {}
    explicit Value(Routine* routine) : type(Type::Function), func_v(routine) {}
    explicit Value(NativeFunction func) : type(Type::NativeFunc), native_func_v(func) {}
    explicit Value(NativeClass* native_class) : type(Type::NativeClass), native_class_v(native_class) {}
    explicit Value(Array* arr) : type(Type::Array), array_v(arr) {}
    explicit Value(Map* map) : type(Type::Map), map_v(map) {}
    explicit Value(Class* cls) : type(Type::Class), class_v(cls) {}
    explicit Value(Instance* instance) : type(Type::Instance), instance_v(instance) {}
    explicit Value(Iterator* iter) : type(Type::Iterator), iterator_v(iter) {}
    explicit Value(StrObj* str_obj) : type(Type::StrObj), str_obj_v(str_obj) {}
    explicit Value(UserData* user_data) : type(Type::UserData), user_data_v(user_data) {}

    /// Builds an error value carrying @p error_code, which must be an interned string so
    /// that equal codes compare equal.
    static Value make_error(String* error_code) {
        Value val;
        val.type = Type::Error;
        val.error_v = error_code;
        return val;
    }

    /// Strict equality: both the tag and the payload must match.
    bool operator==(const Value& other) const {
        return type == other.type && val == other.val;
    }

    /// Strict inequality.
    bool operator!=(const Value& other) const {
        return !(*this == other);
    }

    /// Truthiness of the value, following the semantics of the Zeta language.
    explicit operator bool() const;

    /// Whether the value is a GC-managed object.
    bool is_object() const { return (static_cast<uint8_t>(type) & 0xF0) != 0; }

    // NOTE: the 11 semantic types of the language. Each predicate accepts every internal
    // representation of its semantic type, e.g. is_string() accepts both the interned
    // String and the heap-allocated StrObj.
    /// Whether the value is Null.
    bool is_null() const { return type == Type::Null; }
    /// Whether the value is an Int.
    bool is_int() const { return type == Type::Int; }
    /// Whether the value is a Float.
    bool is_float() const { return type == Type::Float; }
    /// Whether the value is a Bool.
    bool is_bool() const { return type == Type::Bool; }
    /// Whether the value is the error sentinel.
    bool is_error() const { return type == Type::Error; }
    /// Whether the value is a String or a StrObj.
    bool is_string() const { return type == Type::String || type == Type::StrObj; }
    /// Whether the value is a Zeta function or a native function.
    bool is_function() const { return type == Type::Function || type == Type::NativeFunc; }
    /// Whether the value is a Zeta class or a native class.
    bool is_class() const { return type == Type::Class || type == Type::NativeClass; }
    /// Whether the value is an Instance, an Iterator or a UserData.
    bool is_instance() const { return type == Type::Instance || type == Type::UserData || type == Type::Iterator; }
    /// Whether the value is an Array.
    bool is_array() const { return type == Type::Array; }
    /// Whether the value is a Map.
    bool is_map() const { return type == Type::Map; }

    /**
     * @brief Converts the value to a concrete type, applying the language conversions.
     *
     * Supported type parameters:
     *  - integral and floating point types: Int and Float convert to each other;
     *  - bool: only a Bool value converts;
     *  - String*: only an interned String converts, a StrObj must be interned first;
     *  - Routine*, NativeFunction, NativeClass*: the matching function or class value;
     *  - Object*: any GC-managed object;
     *  - Array*, Map*, Class*, Instance*, Iterator*, StrObj*, UserData*: the matching
     *    object type;
     *  - std::string_view and std::string: the content of a String or of a StrObj.
     *
     * @return The converted value, or std::nullopt when the conversion is not possible.
     * @note A returned pointer refers to VM-managed memory: it becomes stale when a garbage
     *       collection moves the object, and a returned std::string_view must not outlive
     *       the object it points into.
     */
    template<typename T>
    std::optional<T> as() const;
};

/**
 * @brief Runtime representation of a compiled function.
 *
 * The VM creates one Routine per prototype when a module is loaded; Zeta code sees it as a
 * function value (Value::Type::Function).
 */
struct Routine{
    std::vector<uint8_t> bytecode; ///< Encoded instructions.
    std::vector<std::pair<uint32_t, uint32_t>> line_info; ///< <bytecode offset, source line> table, sorted by offset.
    std::string module_name; ///< The module this routine belongs to.
    std::vector<Value> constants; ///< Constant pool.
    uint32_t arity; ///< Number of parameters, `this` included for methods.
    uint32_t local_count; ///< Number of local slots, parameters included.
    uint32_t max_stack_size; ///< Max operand stack size.
    Class* owner_class = nullptr; ///< The class this method is defined in, nullptr for plain functions.
};

// TODO: 删掉多余友元, 只保留 VM, GC.

// TODO: using String_ = const String*;
/**
 * @brief An immutable, interned string.
 *
 * Strings are owned by static storage within the VM, so pointers to them stay
 * valid even across garbage collections. Identical contents always map to the same String,
 * which makes pointer comparison a valid equality test.
 *
 * Obtain one with VM::intern_string().
 */
class String {
public:
    friend class VM;
    friend class Map;
    friend class Value;

    /// Returns the characters of the string; always null terminated.
    const char* data() const { return data_; }
    /// Returns the length in bytes, excluding the terminating null character.
    uint32_t length() const { return length_; }
    /// Returns the cached hash of the content.
    uint32_t hash() const { return hash_; }

private:
    char* data_;
    uint32_t length_;
    uint32_t hash_;

    String(const char* str, uint32_t len) : length_(len) {
        data_ = static_cast<char*>(std::malloc(len + 1));
        std::memcpy(data_, str, len);
        data_[len] = '\0';
        hash_ = Utils::hash_string(data_, len);
    }

    explicit String(const char* str) : String(str, std::strlen(str)) {}

    ~String() {
        std::free(data_);
    }
};

/**
 * @brief Base class of every GC-managed heap object.
 *
 * Array, Map, Class, Instance, Iterator, StrObj and UserData all derive from Object. The
 * pointer stored in a Value of a GC type points at an Object, and a garbage collection may
 * move it, so such pointers must not be cached across allocations.
 */
// 16 Bytes
class Object {
public:
    friend class GC;
    friend class VM;
    friend class Iterator;
    friend class Value;

    enum class Type : uint8_t {
        Block, // 16 bytes head + (size - 16) bytes data
        Array,
        Map,
        Class,
        Instance, 
        Iterator,
        StrObj,
        UserData
    };

    /// Returns the runtime type of the object.
    Type type() const { return type_; }

protected:
    // head (16 bytes)
    Type type_;
    uint8_t age_;
    struct {
        uint64_t forward: 63;
        bool marked : 1;
    } gc_word_; // for GC

    Object(Type t) : type_(t) {}
    int size() const;

    template<typename F>
    requires std::is_invocable_v<F, Object**>
    void trace(F&& f);
};

// Block can only be allocated by GC::allocate_block().
// (24 + size) Bytes
class Block : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Array;
    friend class Map;
    friend class StrObj;
    friend class Iterator;
    friend class Object;
    friend class Value;

    enum class ElemType : uint8_t {
        Array,
        Map,
        StrObj
    };

private:
    ElemType elem_type_;
    uint32_t size_; // size of the valid data, exclude the size of the Block instance itself.

    void* data() { return static_cast<void*>(this + 1); } // 8 bytes alignment
    
    Block() = delete;
    Block(uint32_t size, ElemType elem_type) : Object(Type::Block), size_(size), elem_type_(elem_type) {}
};

/**
 * @brief A dynamically sized array of Values, allocated on the GC heap.
 *
 * Create one with VM::new_array().
 */
// 40 Bytes
class Array : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Iterator;
    friend class Object;
    friend class Value;

    /// Returns the number of elements.
    uint32_t size() const { return size_; }
    /// Returns the current capacity, counted in elements.
    uint32_t capacity() const { return capacity_; }

    /// Appends a value.
    /// @note May trigger a garbage collection.
    void add(const Value& value);
    /// Overwrites the element at @p index, which must be within size().
    void set(uint32_t index, const Value& value);
    /// Returns the element at @p index, which must be within size().
    Value get(uint32_t index) const;

    /// Visits every element in order.
    /// @note The callback must not modify the array, because every write has to go through
    ///       the GC write barrier.
    template<typename F>
    requires std::is_invocable_v<F, const Value&> || std::is_invocable_v<F, Value>
    void for_each(F&& f) const {
        Value* entries = (Value*)(data_->data());
        for(uint32_t i = 0; i < size_; i++){
            f(entries[i]);
        }
    }

private:
    uint32_t size_;
    uint32_t capacity_;
    Block* data_;
    GC* gc_;

    Array(GC* gc);
    Array(GC* gc, uint32_t size);
};

// TODO: 目前 Map 只能用驻留字符串查找, 不符合 Zeta 语义层面不区分两种字符串的要求; 
// intern 内置方法删掉; 
// Map 对所有的 key 一律驻留, 如果产生大量随机字符串插入 Map 会导致驻留表膨胀.

/**
 * @brief A hash map from interned String keys to Values, allocated on the GC heap.
 *
 * Create one with VM::new_map().
 */
// 48 Bytes
class Map : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Iterator;
    friend class Object;
    friend class Value;
    friend class Instance;

    /// One key/value slot; keys are always interned strings.
    struct Entry {
        String* key;
        Value value;
    };

    /// Inserts @p value under @p key, replacing any previous binding.
    /// @note May trigger a garbage collection
    void set(String* key, const Value& value);
    /// Returns the value bound to @p key, or std::nullopt when it is absent.
    std::optional<Value> get(String* key) const;
    /// Whether @p key is bound to a value.
    bool contains(String* key) const;
    /// Removes @p key; returns whether it was present.
    bool remove(String* key);

    /// Visits every entry in unspecified order.
    /// @note The callback must not modify the map, because every write has to go through
    ///       the GC write barrier.
    template<typename F>
    requires std::is_invocable_v<F, String*, const Value&> || std::is_invocable_v<F, String*, Value>
    void for_each(F&& f) const {
        Entry* entries = (Entry*)(data_->data());
        for(uint32_t i = 0; i < capacity_; i++){
            if(entries[i].key != kEmpty && entries[i].key != kDeleted){
                f(entries[i].key, entries[i].value);
            }
        }
    }

    /// Hash function applied to keys.
    static uint32_t hash(const String* str) {
        return str->hash_;
    }
    /// Key equality; interning makes the pointer comparison sufficient in practice.
    static bool equal(const String* a, const String* b) {
        // String interning ensures that the second path is generally not triggered
        return a == b || (a->length_ == b->length_ && std::memcmp(a->data_, b->data_, a->length_) == 0); 
    }

private:
    Block* data_;
    uint32_t capacity_;
    uint32_t size_;
    uint32_t deleted_cnt_;
    GC* gc_;

    inline static String* const kEmpty = nullptr;
    inline static String* const kDeleted = reinterpret_cast<String*>(0x1);

    Map(GC* gc);
    Map(GC* gc, uint32_t capacity);
    void rehash(uint32_t new_capacity);
};

/**
 * @brief A Zeta class object, allocated on the GC heap.
 */
// 48 Bytes
class Class : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Object;
    friend class Instance;

    /// Returns the name of the class.
    String* name() const { return name_; }
    /// Returns the base class, or nullptr for a root class.
    Class* base() const { return base_; }
    /// Looks up a method defined directly in this class; base classes are not searched.
    std::optional<Value> get_method(String* method_name) const { return methods_->get(method_name); }

private:
    String* name_;
    Class* base_;
    Map* fields_; // field name -> default value
    Map* methods_;
      
    Class(GC* gc, String* name, Class* base, Map* fields, Map* methods);
};

/**
 * @brief An instance of a Zeta class, allocated on the GC heap.
 *
 * Create one with VM::new_instance().
 */
// 32 Bytes
class Instance : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Object;

    /// Returns the class of this instance.
    const Class* cls() const { return cls_; }
    /// Returns the map that holds the fields and their current values.
    const Map* fields() const { return fields_; }

    /// Returns the value of field @p field_name, or std::nullopt when it does not exist.
    std::optional<Value> get_field(String* field_name) const { return fields_->get(field_name); }
    /// Sets field @p field_name.
    /// @note May trigger a garbage collection.
    void set_field(String* field_name, const Value& value) { fields_->set(field_name, value); }

private:
    Class* cls_;
    Map* fields_; // field name -> value

    Instance(GC* gc, Class* cls);
};

/**
 * @brief Iteration state of a for-in loop over an Array or a Map.
 *
 * Iterator objects are created and driven by the VM; Zeta code only sees them as instance
 * values.
 */
// 32 Bytes
class Iterator : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Object;

private:
    Object* container_; // array or map;
    int index_;

    explicit Iterator(GC* gc, Object* container);

    Value next(Value end) {
        if (container_->type_ == Object::Type::Array) {
            Array* arr = static_cast<Array*>(container_);
            if (index_ < arr->size_) {
                return arr->get(index_++);
            } else {
                return end;
            }
        } else if (container_->type_ == Object::Type::Map) {
            Map* map = static_cast<Map*>(container_);
            while (index_ < map->capacity_) {
                Map::Entry* entries = (Map::Entry*)(map->data_->data());
                if (entries[index_].key != Map::kEmpty && entries[index_].key != Map::kDeleted) {
                    return Value(entries[index_++].key);
                }
                index_++;
            }
            return end;
        }
        assert(false);
        return end;
    }
};

/**
 * @brief A heap-allocated, immutable string object, managed by the GC.
 *
 * StrObj is used for strings created at runtime (VM::new_str_obj()); it is semantically a
 * String, and can be turned into an interned String with VM::intern_string(StrObj*).
 */
// 32 Bytes
class StrObj : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Object;
    friend class Value;

    /// Returns the characters of the string; always null terminated.
    const char* data() const { return static_cast<char*>(data_->data()); }
    /// Returns the length in bytes, excluding the terminating null character.
    uint32_t length() const { return length_; }

private:
    Block* data_;
    uint32_t length_;

    StrObj(GC* gc, const char* str, uint32_t len);
    StrObj(GC* gc, std::string_view str1, std::string_view str2);
};

/**
 * @brief A host-defined type whose instances are wrapped in UserData values.
 *
 * A NativeClass describes one host type: it creates and destroys the host payload and
 * implements field and method access on its behalf. Register it with
 * VM::register_native_class(), which hands ownership of the NativeClass to the VM.
 */
class NativeClass {
public:
    /**
     * @brief Constructs a native type.
     * @param name Name of the type; it is also the global symbol visible from Zeta code.
     * @param vm VM that owns this type; it must not be null.
     */
    explicit NativeClass(const std::string& name, VM* vm) : name_(name), vm_(vm) {
        assert(vm != nullptr);
    }
    virtual ~NativeClass() = default;

    /**
     * @brief Creates the host payload of a new adopted instance.
     *
     * Called by the VM when Zeta code constructs a value of this type, i.e. through
     * VM::new_instance() or a direct call on a NativeClass value. The returned pointer is
     * stored in a freshly allocated UserData whose lifetime is then managed by the GC.
     *
     * @param args Constructor arguments in declaration order, or nullptr when @p argc is 0.
     *        The array is only valid for the duration of the call.
     * @param argc Number of constructor arguments.
     * @return Pointer to the new host payload; it must not be null.
     * @note No VM API, including object creation and function calls, may be invoked inside
     *       this function.
     * @note Report failures by throwing RuntimeException.
     */
    virtual void* create(const Value* args, int argc) = 0;

    /**
     * @brief Destroys a host payload previously returned by create().
     *
     * Called by the GC once the adopted UserData that wraps @p instance becomes unreachable.
     *
     * @param instance Host payload to destroy, exactly the pointer returned by create().
     * @note No VM API, including object creation and function calls, may be invoked inside
     *       this function.
     * @note Must not throw.
     */
    virtual void destroy(void* instance) noexcept = 0;

    /**
     * @brief Reads a field of a host payload.
     *
     * Invoked by the VM when Zeta code reads @p field_name from a UserData of this type.
     *
     * @param instance Host payload the access applies to.
     * @param field_name Interned name of the field.
     * @note The field value must be pushed onto the operand stack of the current frame with
     *       VM::push(); the VM pops it as the result of the read.
     * @note Report failures by throwing RuntimeException.
     */
    virtual void get_field(void* instance, String* field_name) = 0;

    /**
     * @brief Writes a field of a host payload.
     *
     * Invoked by the VM when Zeta code assigns @p field_name on a UserData of this type.
     *
     * @param instance Host payload the access applies to.
     * @param field_name Interned name of the field.
     * @param value New value of the field; it is passed by parameter, so nothing has to be
     *        pushed or popped from the operand stack.
     * @note Report failures by throwing RuntimeException.
     */
    virtual void set_field(void* instance, String* field_name, const Value& value) = 0;

    /**
     * @brief Invokes a method of a host payload.
     *
     * Invoked by the VM when Zeta code, or VM::call_method(), calls @p method_name on a
     * UserData of this type. The VM has already set up an independent native frame whose
     * locals are [this(UserData), arg0, ...], so VM::get_local() / VM::set_local() and the
     * operand stack of that frame can be used.
     *
     * @param instance Host payload the method is called on.
     * @param method_name Interned name of the method.
     * @param argc Number of arguments, excluding `this`; get_local(0) is the receiver and
     *        get_local(1..argc) are the arguments.
     * @note Exactly one return value must be pushed before returning, even for a method that
     *       produces nothing (push Value::kNull in that case).
     * @note The special protocol methods _equals, _iter and _next are invoked by the VM when
     *       the corresponding operator is applied to the UserData; _init is treated as a
     *       normal method.
     * @note The argument count must be validated inside the body; report a mismatch by
     *       throwing RuntimeException.
     */
    virtual void call_method(void* instance, String* method_name, int argc) = 0;

    /// Returns the name of the type.
    const std::string& name() const { return name_; }

protected:
    std::string name_; 
    VM* vm_;
};

/**
 * @brief A wrapper around host-owned data; the wrapper itself is managed by the GC.
 *
 * The payload is either:
 *  - borrowed: owned by the host, never destroyed by the GC; create one with
 *    VM::borrow_user_data();
 *  - adopted: created by NativeClass::create(), owned by the GC, and destroyed through
 *    NativeClass::destroy() once the wrapper becomes unreachable; create one with
 *    VM::new_instance() on a NativeClass value.
 */
class UserData : public Object {
public:
    friend class GC;

    /// Reads field @p field_name; the result is pushed onto the current frame's stack.
    void get_field(String* field_name) { type_->get_field(data_, field_name); }
    /// Writes field @p field_name.
    void set_field(String* field_name, const Value& value) { type_->set_field(data_, field_name, value); }
    /// Calls method @p method_name on the payload; @p argc excludes the receiver.
    void call_method(String* method_name, int argc) { type_->call_method(data_, method_name, argc); }
    
    /// Returns the host payload.
    void* data() const { return data_; }
    /// Returns the type that describes the payload.
    NativeClass* native_class() const { return type_; }

    /// Whether the payload is adopted, i.e. owned by the GC rather than by the host.
    bool is_adopted() const { return index_ >= 0; } 

private:
    void* data_ = nullptr;
    NativeClass* type_ = nullptr;
    int index_ = -1; // -1 for borrowed UserData, >= 0 for adopted UserData

    UserData(void* data, NativeClass* type) : Object(Object::Type::UserData), data_(data), type_(type), index_(-1) {}
    UserData() : Object(Object::Type::UserData) {}
};

inline int Object::size() const {
    switch (type_) {
        case Object::Type::Block:       return static_cast<const Block*>(this)->size_ + sizeof(Block);
        case Object::Type::Array:       return sizeof(Array);
        case Object::Type::Map:         return sizeof(Map);
        case Object::Type::Class:       return sizeof(Class);
        case Object::Type::Instance:    return sizeof(Instance);
        case Object::Type::Iterator:    return sizeof(Iterator);
        case Object::Type::StrObj:      return sizeof(StrObj);
        case Object::Type::UserData:    return sizeof(UserData);
    }
    return 0;
}

// nullptr should not be traced.
template<typename F>
requires std::is_invocable_v<F, Object**>
inline void Object::trace(F&& f) {
    switch (type_) {
        case Object::Type::Block: {
            Block* blk = static_cast<Block*>(this);
            switch (blk->elem_type_) {
                case Block::ElemType::Array: {
                    Value* elem = (Value*)(blk->data());
                    uint32_t capacity = (blk->size_) / sizeof(Value);
                    for(uint32_t i = 0; i < capacity; i++){
                        if(elem[i].is_object()){
                            f(&elem[i].object_v);
                        }
                    }
                    break;
                }
                case Block::ElemType::Map: {
                    Map::Entry* entries = (Map::Entry*)(blk->data());
                    uint32_t capacity = (blk->size_) / sizeof(Map::Entry);
                    for(uint32_t i = 0; i < capacity; i++){
                        if(entries[i].key != Map::kEmpty && entries[i].key != Map::kDeleted && entries[i].value.is_object()){
                            f(&entries[i].value.object_v);
                        }
                    }
                    break;
                }
                case Block::ElemType::StrObj: break; // StrObj does not contain any Object*
                default: assert(false); break;
            }
            break;
        }
        case Object::Type::Array: {
            Array* arr = static_cast<Array*>(this);
            f((Object**)(&(arr->data_)));
            break;
        }
        case Object::Type::Map: {
            Map* map = static_cast<Map*>(this);
            f((Object**)(&(map->data_)));
            break;
        }
        case Object::Type::Class: {
            Class* cls = static_cast<Class*>(this);
            if(cls->base_) {
                f((Object**)(&cls->base_));
            }
            f((Object**)(&(cls->fields_)));
            f((Object**)(&(cls->methods_)));
            break;
        }
        case Object::Type::Instance: {
            Instance* instance = static_cast<Instance*>(this);
            f((Object**)(&(instance->cls_)));
            f((Object**)(&(instance->fields_)));
            break;
        }
        case Object::Type::Iterator: {
            Iterator* iter = static_cast<Iterator*>(this);
            f(&(iter->container_));
            break;
        }
        case Object::Type::StrObj: {
            StrObj* str_obj = static_cast<StrObj*>(this);
            f((Object**)(&(str_obj->data_)));
            break;
        }
        case Object::Type::UserData: break;
    }
}

inline Value::operator bool() const  {
    switch (type) {
        case Type::Null: return false;
        case Type::Int: return static_cast<bool>(int_v);
        case Type::Float: return static_cast<bool>(float_v);
        case Type::Bool: return static_cast<bool>(bool_v);
        case Type::String: return string_v->length() > 0;
        case Type::StrObj: return str_obj_v->length() > 0;
        case Type::Array: return array_v->size() > 0;
        case Type::Map: return map_v->size() > 0;
        case Type::Error:
        case Type::Function:
        case Type::NativeFunc:
        case Type::NativeClass:
        case Type::Class:
        case Type::Instance:
        case Type::Iterator:
        case Type::UserData:
            return true;
    }
    return false;
}

// NOTE: Pay attention to the lifetime of the pointer types and of string_view, and to the
// GC points they may cross, to avoid dangling references. Do not keep them around.
template<typename T>
inline std::optional<T> Value::as() const {
    if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>) {
        if (type == Value::Type::Int) {
            return std::make_optional(static_cast<T>(int_v));
        } else if (type == Value::Type::Float) {
            return std::make_optional(static_cast<T>(float_v));
        } else {
            return std::nullopt;
        }
    } else if constexpr (std::is_floating_point_v<T>) {
        if (type == Value::Type::Float) {
            return std::make_optional(static_cast<T>(float_v));
        } else if (type == Value::Type::Int) {
            return std::make_optional(static_cast<T>(int_v));
        } else {
            return std::nullopt;
        }
    } else if constexpr (std::is_same_v<T, bool>) {
        return type == Value::Type::Bool ? std::make_optional(bool_v != 0) : std::nullopt;
    } else if constexpr (std::is_same_v<T, String*>) {
        return type == Value::Type::String ? std::make_optional(string_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, Routine*>) {
        return type == Value::Type::Function ? std::make_optional(func_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, NativeFunction>) {
        return type == Value::Type::NativeFunc ? std::make_optional(native_func_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, Object*>) {
        return is_object() ? std::make_optional(object_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, NativeClass*>) {
        return type == Value::Type::NativeClass ? std::make_optional(native_class_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, Array*>) {
        return type == Value::Type::Array ? std::make_optional(array_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, Map*>) {
        return type == Value::Type::Map ? std::make_optional(map_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, Class*>) {
        return type == Value::Type::Class ? std::make_optional(class_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, Instance*>) {
        return type == Value::Type::Instance ? std::make_optional(instance_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, Iterator*>) {
        return type == Value::Type::Iterator ? std::make_optional(iterator_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, StrObj*>) {
        return type == Value::Type::StrObj ? std::make_optional(str_obj_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, UserData*>) {
        return type == Value::Type::UserData ? std::make_optional(user_data_v) : std::nullopt;
    } else if constexpr (std::is_same_v<T, std::string_view>) {
        if (type == Value::Type::String) {
            return std::make_optional(std::string_view(string_v->data(), string_v->length()));
        } else if (type == Value::Type::StrObj) {
            return std::make_optional(std::string_view(str_obj_v->data(), str_obj_v->length()));
        } else {
            return std::nullopt;
        }
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (type == Value::Type::String) {
            return std::make_optional(std::string(string_v->data(), string_v->length()));
        } else if (type == Value::Type::StrObj) {
            return std::make_optional(std::string(str_obj_v->data(), str_obj_v->length()));
        } else {
            return std::nullopt;
        }
    } else {
        static_assert(false, "Unsupported type for Value::as<T>()");
    }
}

}
