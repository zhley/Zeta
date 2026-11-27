#include "value.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <string_view>

#include "gc.h"
#include "vm.h"

namespace Zeta {

const Value Value::kNull = Value();

// NOTE: Every member function (constructors included) of these Object subclasses that may
// trigger a GC internally must open with `GCLockGuard lock(gc);`, otherwise `this` may be
// invalidated.

// TODO: 公开 API 需注明是否可能触发 GC.

// Array
Array::Array(GC* gc) : Object(Object::Type::Array), size_(0), capacity_(8), gc_(gc){
    gc->lock();
    Block* blk = gc->allocate_block(capacity_ * sizeof(Value), Block::ElemType::Array);
    gc->write_barrier(this, (Object**)(&data_), blk);
    std::memset(data_->data(), 0, data_->size());
    gc->unlock();
}

Array::Array(GC* gc, uint32_t size) : Object(Object::Type::Array), size_(size), gc_(gc){
    gc->lock();
    capacity_ = 1;
    while(capacity_ < size) capacity_ <<= 1;
    Block* blk = gc->allocate_block(capacity_ * sizeof(Value), Block::ElemType::Array);
    gc->write_barrier(this, (Object**)(&data_), blk);
    std::memset(data_->data(), 0, data_->size());
    gc->unlock();
}

void Array::add(const Value& value){
    gc_->lock();
    if(size_ == capacity_){
        capacity_ <<= 1;
        Block* new_data = gc_->allocate_block(capacity_ * sizeof(Value), Block::ElemType::Array);
        std::memset(new_data->data(), 0, new_data->size());
        for(int i = 0; i < size_; i++){
            gc_->write_barrier(new_data, (Value*)(new_data->data()) + i, ((Value*)(data_->data()))[i]);
        }
        gc_->write_barrier(this, (Object**)(&data_), new_data);
    }
    Value* ptr = (Value*)(data_->data());
    gc_->write_barrier(data_, ptr + size_, value);
    size_++;
    gc_->unlock();
}

void Array::set(uint32_t index, const Value& value){
    assert(index < size_); // caller should check the index first
    Value* ptr = (Value*)(data_->data());
    gc_->write_barrier(data_, ptr + index, value);
}

Value Array::get(uint32_t index) const{
    assert(index < size_);
    Value* ptr = (Value*)(data_->data());
    return ptr[index];
}

// Map
Map::Map(GC* gc) : Object(Object::Type::Map), capacity_(8), size_(0), deleted_cnt_(0), gc_(gc){
    gc->lock();
    Block* blk = gc->allocate_block(capacity_ * sizeof(Entry), Block::ElemType::Map);
    gc->write_barrier(this, (Object**)(&data_), blk);
    std::memset(data_->data(), 0xFF, data_->size());
    gc->unlock();
} 

Map::Map(GC* gc, uint32_t min_capacity) : Object(Object::Type::Map), size_(0), deleted_cnt_(0), gc_(gc){
    gc->lock();
    capacity_ = 4;
    while(capacity_ < min_capacity) capacity_ <<= 1;
    Block* blk = gc->allocate_block(capacity_ * sizeof(Entry), Block::ElemType::Map);
    gc->write_barrier(this, (Object**)(&data_), blk);
    std::memset(data_->data(), 0xFF, data_->size());
    gc->unlock();
}

const Value Map::kEmpty = [](){ Value v; v.type = static_cast<Value::Type>(0xFF); v.val = UINT64_MAX; return v; }();
const Value Map::kDeleted = [](){ Value v; v.type = static_cast<Value::Type>(0xFE); v.val = 0; return v; }();

uint32_t Map::hash(const Value& key) {
    switch (key.type) {
        case Value::Type::String: return key.string_v->hash();
        case Value::Type::StrObj: return key.str_obj_v->hash();
        case Value::Type::Null: return 0x0d000721;
        case Value::Type::Int: return static_cast<uint32_t>(key.int_v ^ (key.int_v >> 32));
        case Value::Type::Float: {
            if (key.float_v == 0.0) return 0;
            uint64_t bits = std::bit_cast<uint64_t>(key.float_v);
            return static_cast<uint32_t>(bits ^ (bits >> 32));
        }
        case Value::Type::Bool: return key.bool_v ? 3141592653u : 2718281828u;
        case Value::Type::Function: return Utils::hash_pointer(key.func_v);
        case Value::Type::NativeFunc: return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(key.native_func_v) >> 3);
        case Value::Type::NativeClass: return Utils::hash_pointer(key.native_class_v);
        case Value::Type::Error: return Utils::hash_pointer(key.error_v);
        case Value::Type::Array: return key.array_v->id() * 2654435761u;
        case Value::Type::Map: return key.map_v->id() * 2654435761u;
        case Value::Type::Class: return key.class_v->id() * 2654435761u;
        case Value::Type::Instance: return key.instance_v->id() * 2654435761u;
        case Value::Type::Iterator: return key.iterator_v->id() * 2654435761u;
        case Value::Type::UserData: return key.user_data_v->id() * 2654435761u;
    }
    assert(false);
    return 0;
}

bool Map::equal(const Value& a, const Value& b) {
    if (a == b) return true;
    switch (a.type) {
        case Value::Type::String: {
            if (b.type == Value::Type::String) {
                assert(!(a.string_v->length() == b.string_v->length() && std::strcmp(a.string_v->data(), b.string_v->data()) == 0));
                return false;
            } else if (b.type == Value::Type::StrObj) {
                return std::strcmp(a.string_v->data(), b.str_obj_v->data()) == 0;
            }
            return false;
        }
        case Value::Type::StrObj: {
            if (b.type == Value::Type::StrObj) {
                return std::strcmp(a.str_obj_v->data(), b.str_obj_v->data()) == 0;
            } else if (b.type == Value::Type::String) {
                return std::strcmp(a.str_obj_v->data(), b.string_v->data()) == 0;
            }
            return false;
        }
        default: return false;
    }
}

void Map::set(const Value& key, const Value& value){
    gc_->lock();
    if((size_ + deleted_cnt_) * 2 > capacity_){
        rehash(capacity_ * 2);
    }
    uint32_t idx = hash(key) & (capacity_ - 1);
    uint32_t first_deleted = capacity_;
    Entry* entries = (Entry*)(data_->data());
    while(entries[idx].key != kEmpty){
        if(equal(entries[idx].key, key)){
            gc_->write_barrier(data_, &entries[idx].value, value);
            gc_->unlock();
            return;
        }
        if(first_deleted == capacity_ && entries[idx].key == kDeleted){
            first_deleted = idx;
        }
        idx = (idx + 1) & (capacity_ - 1);
    }
    if(first_deleted < capacity_){
        idx = first_deleted;
        deleted_cnt_--;
    }
    gc_->write_barrier(data_, &entries[idx].key, key);
    gc_->write_barrier(data_, &entries[idx].value, value);
    size_++;
    gc_->unlock();
}

std::optional<Value> Map::get(const Value& key) const{
    uint32_t idx = hash(key) & (capacity_ - 1);
    Entry* entries = (Entry*)(data_->data());
    while(entries[idx].key != kEmpty){
        if(equal(entries[idx].key, key)){
            return std::optional<Value>(entries[idx].value);
        }
        idx = (idx + 1) & (capacity_ - 1);
    }
    return std::nullopt;
}

bool Map::contains(const Value& key) const {
    uint32_t idx = hash(key) & (capacity_ - 1);
    Entry* entries = (Entry*)(data_->data());
    while(entries[idx].key != kEmpty){
        if(equal(entries[idx].key, key)){
            return true;
        }
        idx = (idx + 1) & (capacity_ - 1);
    }
    return false;
}

bool Map::remove(const Value& key){
    uint32_t idx = hash(key) & (capacity_ - 1);
    Entry* entries = (Entry*)(data_->data());
    while(entries[idx].key != kEmpty){
        if(equal(entries[idx].key, key)){
            gc_->write_barrier(data_, &entries[idx].key, kDeleted);
            size_--;
            deleted_cnt_++;
            return true;
        }
        idx = (idx + 1) & (capacity_ - 1);
    }
    return false;
}

// new_capacity must be the power of 2 and larger than old capacity.
void Map::rehash(uint32_t new_capacity){
    gc_->lock();

    Entry* old_entries = (Entry*)(data_->data());
    uint32_t old_capacity = capacity_;

    capacity_ = new_capacity;
    Block* new_data = gc_->allocate_block(capacity_ * sizeof(Entry), Block::ElemType::Map);
    std::memset(new_data->data(), 0xFF, new_data->size());
    gc_->write_barrier(this, (Object**)(&data_), new_data);
    Entry* entries = (Entry*)(data_->data());
    size_ = 0;
    deleted_cnt_ = 0;

    for(uint32_t i = 0; i < old_capacity; i++){
        if(old_entries[i].key != kEmpty && old_entries[i].key != kDeleted){
            uint32_t idx = hash(old_entries[i].key) & (capacity_ - 1);
            while(entries[idx].key != kEmpty){
                idx = (idx + 1) & (capacity_ - 1);
            }
            gc_->write_barrier(data_, &entries[idx].key, old_entries[i].key);
            gc_->write_barrier(data_, &entries[idx].value, old_entries[i].value);
            size_++;
        }
    }
    gc_->unlock();
}

// Class
Class::Class(GC* gc, String* name, Class* base, Map* fields, Map* methods) : Object(Object::Type::Class), name_(name) {
    gc->write_barrier(this, (Object**)(&this->base_), base);
    gc->write_barrier(this, (Object**)(&this->fields_), fields);
    gc->write_barrier(this, (Object**)(&this->methods_), methods);
}

// Instance
Instance::Instance(GC* gc, Class* cls) : Object(Object::Type::Instance) {
    gc->lock();
    gc->write_barrier(this, (Object**)(&this->cls_), cls);
    Map* fields = gc->allocate<Map>(gc, cls->fields()->size());
    Class* classes = cls;
    while(classes) {
        classes->fields()->for_each([&fields](const Value& key, const Value& value){
            if(!fields->contains(key)) {
                fields->set(key, value);
            }
        });
        classes = classes->base();
    }
    gc->write_barrier(this, (Object**)(&this->fields_), fields);
    gc->unlock();
}

// Iterator
Iterator::Iterator(GC* gc, Object* container) : Object(Type::Iterator), index_(0) {
    assert(container->type() == Object::Type::Array || container->type() == Object::Type::Map);
    gc->write_barrier(this, &this->container_, container);
}

Value Iterator::next() {
    if (container_->type() == Object::Type::Array) {
        Array* arr = static_cast<Array*>(container_);
        if (index_ < arr->size()) {
            return arr->get(index_++);
        } else {
            return Value::make_error(ZETA_STRING("End"));
        }
    } else if (container_->type() == Object::Type::Map) {
        Map* map = static_cast<Map*>(container_);
        while (index_ < map->capacity_) {
            Map::Entry* entries = (Map::Entry*)(map->data_->data());
            if (entries[index_].key != Map::kEmpty && entries[index_].key != Map::kDeleted) {
                return Value(entries[index_++].key);
            }
            index_++;
        }
        return Value::make_error(ZETA_STRING("End"));
    }
    assert(false);
    return Value::make_error(ZETA_STRING("End"));
}

// String object
StrObj::StrObj(GC* gc, const char* str, uint32_t len) : Object(Object::Type::StrObj), length_(len) {
    gc->lock();
    Block* blk = gc->allocate_block(len + 1, Block::ElemType::StrObj);
    std::memcpy(blk->data(), str, len);
    ((char*)blk->data())[len] = '\0';
    gc->write_barrier(this, (Object**)(&data_), blk);
    hash_ = Utils::hash_string(static_cast<const char*>(data_->data()), length_);
    gc->unlock();
}

StrObj::StrObj(GC* gc, std::string_view str1, std::string_view str2) : Object(Object::Type::StrObj), length_(str1.length() + str2.length()) {
    gc->lock();
    Block* blk = gc->allocate_block(length_ + 1, Block::ElemType::StrObj);
    std::memcpy(blk->data(), str1.data(), str1.length());
    std::memcpy((char*)blk->data() + str1.length(), str2.data(), str2.length());
    ((char*)blk->data())[length_] = '\0';
    gc->write_barrier(this, (Object**)(&data_), blk);
    hash_ = Utils::hash_string(static_cast<const char*>(data_->data()), length_);
    gc->unlock();
}

namespace {

constexpr std::size_t kMaxContainerDepth = 3;

std::size_t utf8_char_len(const std::string& text, std::size_t offset) {
    const auto lead = static_cast<unsigned char>(text[offset]);
    std::size_t len = 1;
    if ((lead & 0xE0) == 0xC0) {
        len = 2;
    } else if ((lead & 0xF0) == 0xE0) {
        len = 3;
    } else if ((lead & 0xF8) == 0xF0) {
        len = 4;
    }
    return std::min(len, text.size() - offset);
}

std::size_t utf8_offset(const std::string& text, std::size_t count) {
    std::size_t offset = 0;
    for (std::size_t seen = 0; seen < count && offset < text.size(); ++seen) {
        offset += utf8_char_len(text, offset);
    }
    return offset;
}

void append_escaped(std::string& out, std::string_view text) {
    out.push_back('"');
    for (const char ch : text) {
        const auto byte = static_cast<unsigned char>(ch);
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (byte < 0x20 || byte == 0x7F) {
                    out += std::format("\\x{:02x}", static_cast<unsigned int>(byte));
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    out.push_back('"');
}

void append_text(std::string& out, std::string_view text, bool quoted) {
    if (quoted) {
        append_escaped(out, text);
    } else {
        out += text;
    }
}

void append_float(std::string& out, double value) {
    std::string text = std::format("{}", value);
    if (std::isfinite(value) && text.find_first_of(".eE") == std::string::npos) {
        text += ".0";
    }
    out += text;
}

void append_value(std::string& out, const Value& val, bool show_type, std::size_t depth, bool quote_string);

void append_array(std::string& out, const Array* array, std::size_t depth) {
    out.push_back('[');
    if (depth >= kMaxContainerDepth) {
        out += "...";
    } else {
        for (uint32_t i = 0; i < array->size(); ++i) {
            if (i > 0) out += ", ";
            append_value(out, array->get(i), false, depth + 1, true);
        }
    }
    out.push_back(']');
}

void append_map(std::string& out, const Map* map, std::size_t depth) {
    out.push_back('{');
    if (depth >= kMaxContainerDepth) {
        out += "...";
    } else {
        bool first = true;
        map->for_each([&out, depth, &first](const Value& key, const Value& value) {
            if (!first) out += ", ";
            first = false;
            append_value(out, key, false, depth + 1, true);
            out += ": ";
            append_value(out, value, false, depth + 1, true);
        });
    }
    out.push_back('}');
}

void append_instance(std::string& out, const Instance* instance, std::size_t depth) {
    out += instance->cls()->name()->data();
    out.push_back('{');
    if (depth >= kMaxContainerDepth) {
        out += "...";
    } else {
        bool first = true;
        instance->fields()->for_each([&out, depth, &first](const Value& key, const Value& value) {
            if (!first) out += ", ";
            first = false;
            if (key.is_string()) {
                out += *key.as<std::string_view>();
            } else {
                append_value(out, key, false, depth + 1, true);
            }
            out += ": ";
            append_value(out, value, false, depth + 1, true);
        });
    }
    out.push_back('}');
}

void append_iterator(std::string& out, const Iterator* iterator) {
    const Object* container = iterator->container();
    out += std::format("<iterator {} of {}>", iterator->index(),
                       container->type() == Object::Type::Array ? "Array" : "Map");
}

void append_value(std::string& out, const Value& val, bool show_type, std::size_t depth, bool quote_string) {
    if (show_type) {
        out += VM::type_name(val)->data();
    }
    const std::size_t payload_start = out.size();
    if (show_type) out.push_back('(');

    switch (val.type) {
        case Value::Type::Null:
            if (!show_type) out += "null";
            break;
        case Value::Type::Int:
            out += std::format("{}", val.int_v);
            break;
        case Value::Type::Float:
            append_float(out, val.float_v);
            break;
        case Value::Type::Bool:
            out += val.bool_v ? "true" : "false";
            break;
        case Value::Type::String:
            append_text(out, std::string_view(val.string_v->data(), val.string_v->length()),
                        show_type || quote_string);
            break;
        case Value::Type::StrObj:
            append_text(out, std::string_view(val.str_obj_v->data(), val.str_obj_v->length()),
                        show_type || quote_string);
            break;
        case Value::Type::Error:
            if (show_type) {
                append_escaped(out, std::string_view(val.error_v->data(), val.error_v->length()));
            } else {
                out += "<error: ";
                out += std::string_view(val.error_v->data(), val.error_v->length());
                out += ">";
            }
            break;
        case Value::Type::Function:
            if (!show_type) out += "<function>";
            break;
        case Value::Type::NativeFunc:
            if (!show_type) out += "<native function>";
            break;
        case Value::Type::Class:
            if (!show_type) out += "<class ";
            out += val.class_v->name()->data();
            if (!show_type) out += ">";
            break;
        case Value::Type::NativeClass:
            if (!show_type) out += "<native class ";
            out += val.native_class_v->name();
            if (!show_type) out += ">";
            break;
        case Value::Type::Array:
            append_array(out, val.array_v, depth);
            break;
        case Value::Type::Map:
            append_map(out, val.map_v, depth);
            break;
        case Value::Type::Instance:
            append_instance(out, val.instance_v, depth);
            break;
        case Value::Type::Iterator:
            if (!show_type) append_iterator(out, val.iterator_v);
            break;
        case Value::Type::UserData:
            if (!show_type) out += "<userdata ";
            out += val.user_data_v->native_class()->name();
            if (!show_type) out += ">";
            break;
    }

    if (show_type) {
        if (out.size() == payload_start + 1) {
            out.resize(payload_start);
        } else {
            out.push_back(')');
        }
    }
}

} // namespace

namespace detail {

std::string format_value(const Value& val, bool show_type, std::size_t max_width) {
    std::string text;
    append_value(text, val, show_type, 0, false);
    if (max_width == 0 || utf8_offset(text, max_width) >= text.size()) {
        return text;
    }
    if (max_width > 3) {
        text.resize(utf8_offset(text, max_width - 3));
        text += "...";
    } else {
        text.resize(utf8_offset(text, max_width));
    }
    return text;
}

} // namespace detail

}
