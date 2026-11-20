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

using NativeFunction = void(*)(VM* vm, int argc);

// TODO: 标出哪些操作会触发 GC.

// NOTE: 程序正常的情况下, Value 的值部分一定是有效的, 不会出现空指针, 表示空值一定是用 Null.
// 16 Bytes
struct Value {
    static const Value kNull;
    static const Value kError;

    // NOTE: 类型与值域一一对应; 0x00 - 0x0F 为非 GC 对象, 0x10 起为 GC 对象 (见 is_object()).
    enum class Type : uint8_t {
        Null = 0x00,
        Int,
        Float,
        Bool,
        String, // interned string
        Function,
        NativeFunc,
        NativeClass,
        Error, // flag for error, val is error code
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
        uint64_t error_v;
        Array* array_v;
        Map* map_v;
        Class* class_v;
        Instance* instance_v;
        Iterator* iterator_v;
        StrObj* str_obj_v;
        UserData* user_data_v;
        Object* object_v;
        uint64_t val;
    }; // NOTE: 每个域都必须占满 8 字节.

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
    Value(Type t, uint64_t v) : type(t), val(v) {}

    // strict equality check
    bool operator==(const Value& other) const {
        return type == other.type && val == other.val;
    }

    bool operator!=(const Value& other) const {
        return !(*this == other);
    }

    explicit operator bool() const;

    bool is_object() const { return (static_cast<uint8_t>(type) & 0xF0) != 0; }

    // NOTE: 语义层面的 11 种类型
    bool is_null() const { return type == Type::Null; }
    bool is_int() const { return type == Type::Int; }
    bool is_float() const { return type == Type::Float; }
    bool is_bool() const { return type == Type::Bool; }
    bool is_error() const { return type == Type::Error; }
    bool is_string() const { return type == Type::String || type == Type::StrObj; }
    bool is_function() const { return type == Type::Function || type == Type::NativeFunc; }
    bool is_class() const { return type == Type::Class || type == Type::NativeClass; }
    bool is_instance() const { return type == Type::Instance || type == Type::UserData || type == Type::Iterator; }
    bool is_array() const { return type == Type::Array; }
    bool is_map() const { return type == Type::Map; }

    template<typename T>
    std::optional<T> as() const;
};

struct Routine{
    std::vector<uint8_t> bytecode;
    std::vector<std::pair<uint32_t, uint32_t>> line_info;
    std::string module_name; // the module this routine belongs to
    std::vector<Value> constants;
    uint32_t arity;
    uint32_t local_count;
    uint32_t max_stack_size; // max operand stack size
    Class* owner_class = nullptr; // the class this method is defined in, nullptr for plain functions; set at module load time
};

// TODO: 删掉多余友元, 只保留 VM, GC.

// TODO: using String_ = const String*;
// immutable string
// String directly managed by VM
class String {
public:
    friend class VM;
    friend class Map;
    friend class Value;

    const char* data() const { return data_; }
    uint32_t length() const { return length_; }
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

// allocated on heap, managed by GC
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

// 40 Bytes
class Array : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Iterator;
    friend class Object;
    friend class Value;

    uint32_t size() const { return size_; }
    uint32_t capacity() const { return capacity_; }

    void add(const Value& value);
    void set(uint32_t index, const Value& value);
    Value get(uint32_t index) const;

    // function f should not modify the array because write barrier must be called when elements are modified.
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

// 48 Bytes
class Map : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Iterator;
    friend class Object;
    friend class Value;
    friend class Instance;

    struct Entry {
        String* key;
        Value value;
    };

    void set(String* key, const Value& value);
    std::optional<Value> get(String* key) const;
    bool contains(String* key) const;
    bool remove(String* key);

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

    static uint32_t hash(const String* str) {
        return str->hash_;
    }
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

// 48 Bytes
class Class : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Object;
    friend class Instance;

    String* name() const { return name_; }
    Class* base() const { return base_; }
    std::optional<Value> get_method(String* method_name) const { return methods_->get(method_name); }

private:
    String* name_;
    Class* base_;
    Map* fields_; // field name -> default value
    Map* methods_;
      
    Class(GC* gc, String* name, Class* base, Map* fields, Map* methods);
};

// 32 Bytes
class Instance : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Object;

    const Class* cls() const { return cls_; }
    const Map* fields() const { return fields_; }

    std::optional<Value> get_field(String* field_name) const { return fields_->get(field_name); }
    void set_field(String* field_name, const Value& value) { fields_->set(field_name, value); }

private:
    Class* cls_;
    Map* fields_; // field name -> value

    Instance(GC* gc, Class* cls);
};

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

    Value next() {
        if(container_->type_ == Object::Type::Array){
            Array* arr = static_cast<Array*>(container_);
            if(index_ < arr->size_){
                return arr->get(index_++);
            } else {
                return Value::kError;
            }
        } else if(container_->type_ == Object::Type::Map){
            Map* map = static_cast<Map*>(container_);
            while(index_ < map->capacity_){
                Map::Entry* entries = (Map::Entry*)(map->data_->data());
                if(entries[index_].key != Map::kEmpty && entries[index_].key != Map::kDeleted){
                    return Value(entries[index_++].key);
                }
                index_++;
            }
            return Value::kError;
        }
        assert(false);
        return Value::kError;
    }
};

// normal immutable string object, allocated on heap, managed by GC 
// 32 Bytes
class StrObj : public Object {
public:
    friend class GC;
    friend class VM;
    friend class Object;
    friend class Value;

    const char* data() const { return static_cast<char*>(data_->data()); }
    uint32_t length() const { return length_; }

private:
    Block* data_;
    uint32_t length_;

    StrObj(GC* gc, const char* str, uint32_t len);
    StrObj(GC* gc, std::string_view str1, std::string_view str2);
};

// NOTE: 它的实例代表一个类型, 有宿主向 VM 注册, VM 管理实例.
// a NativeClass instance represents a type of host-owned data that can be wrapped in a UserData object.
class NativeClass {
public:
    explicit NativeClass(const std::string& name, VM* vm) : name_(name), vm_(vm) {
        assert(vm != nullptr);
    }
    virtual ~NativeClass() = default;

    // NOTE: 下面两个函数内不可调用任何 vm API, 包括创建对象, 函数调用等.
    virtual void* create(const Value* args, int argc) = 0;
    virtual void destroy(void* instance) = 0;

    // Read field: push the result onto the current frame operand stack.
    virtual void get_field(void* instance, String* field_name) = 0;

    // Write field: value is passed by parameter.
    virtual void set_field(void* instance, String* field_name, const Value& value) = 0;

    // Invoke method: VM has already set up an independent native frame whose
    // locals are [this(UserData), arg0, ...]; argc counts only the arguments, excluding `this`.
    // Implementation must push exactly one return value.
    // Special protocol methods (_equals, _iter, _next) will be invoked by VM when the corresponding operator is used on the UserData object.
    // _init is treated as a normal method.
    virtual void call_method(void* instance, String* method_name, int argc) = 0;

    const std::string& name() const { return name_; }

protected:
    std::string name_; 
    VM* vm_;
};

// UserData is a wrapper for host-owned data, itself managed by GC.
// borrowed: `data` 的生命周期由宿主管理, GC 不会销毁它.
// adopted:  由 NativeClass::create() 创建, `data` 的生命周期由 GC 管理, 不可达时调用 NativeClass::destroy().
class UserData : public Object {
public:
    friend class GC;

    void get_field(String* field_name) { type_->get_field(data_, field_name); }
    void set_field(String* field_name, const Value& value) { type_->set_field(data_, field_name, value); }
    void call_method(String* method_name, int argc) { type_->call_method(data_, method_name, argc); }
    
    void* data() const { return data_; }
    NativeClass* native_class() const { return type_; }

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

// NOTE: 指针类型和 string_view 需要注意生命周期和潜在的 GC 时机, 避免悬空. 不要长期保存.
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
