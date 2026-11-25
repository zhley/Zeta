#include "value.h"

#include <cassert>
#include <cstring>

#include "gc.h"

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
    std::memset(data_->data(), 0, data_->size());
    gc->unlock();
} 

Map::Map(GC* gc, uint32_t min_capacity) : Object(Object::Type::Map), size_(0), deleted_cnt_(0), gc_(gc){
    gc->lock();
    capacity_ = 4;
    while(capacity_ < min_capacity) capacity_ <<= 1;
    Block* blk = gc->allocate_block(capacity_ * sizeof(Entry), Block::ElemType::Map);
    gc->write_barrier(this, (Object**)(&data_), blk);
    std::memset(data_->data(), 0, data_->size());
    gc->unlock();
}

void Map::set(String* key, const Value& value){
    gc_->lock();
    if((size_ + deleted_cnt_) * 2 > capacity_){
        rehash(capacity_ * 2);
    }
    uint32_t idx = hash(key) & (capacity_ - 1);
    uint32_t first_deleted = capacity_;
    Entry* entries = (Entry*)(data_->data());
    while(entries[idx].key != kEmpty){
        if(entries[idx].key == key){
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
    entries[idx].key = key;
    gc_->write_barrier(data_, &entries[idx].value, value);
    size_++;
    gc_->unlock();
}

std::optional<Value> Map::get(String* key) const{
    uint32_t idx = hash(key) & (capacity_ - 1);
    Entry* entries = (Entry*)(data_->data());
    while(entries[idx].key != kEmpty){
        if(entries[idx].key == key){
            return std::optional<Value>(entries[idx].value);
        }
        idx = (idx + 1) & (capacity_ - 1);
    }
    return std::nullopt;
}

bool Map::contains(String* key) const {
    uint32_t idx = hash(key) & (capacity_ - 1);
    Entry* entries = (Entry*)(data_->data());
    while(entries[idx].key != kEmpty){
        if(entries[idx].key == key){
            return true;
        }
        idx = (idx + 1) & (capacity_ - 1);
    }
    return false;
}

bool Map::remove(String* key){
    uint32_t idx = hash(key) & (capacity_ - 1);
    Entry* entries = (Entry*)(data_->data());
    while(entries[idx].key != kEmpty){
        if(entries[idx].key == key){
            entries[idx].key = kDeleted;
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
    std::memset(new_data->data(), 0, new_data->size());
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
            entries[idx].key = old_entries[i].key;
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
        classes->fields()->for_each([&fields](String* key, const Value& value){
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

// String object
StrObj::StrObj(GC* gc, const char* str, uint32_t len) : Object(Object::Type::StrObj), length_(len) {
    gc->lock();
    Block* blk = gc->allocate_block(len + 1, Block::ElemType::StrObj);
    std::memcpy(blk->data(), str, len);
    ((char*)blk->data())[len] = '\0';
    gc->write_barrier(this, (Object**)(&data_), blk);
    gc->unlock();
}

StrObj::StrObj(GC* gc, std::string_view str1, std::string_view str2) : Object(Object::Type::StrObj), length_(str1.length() + str2.length()) {
    gc->lock();
    Block* blk = gc->allocate_block(length_ + 1, Block::ElemType::StrObj);
    std::memcpy(blk->data(), str1.data(), str1.length());
    std::memcpy((char*)blk->data() + str1.length(), str2.data(), str2.length());
    ((char*)blk->data())[length_] = '\0';
    gc->write_barrier(this, (Object**)(&data_), blk);
    gc->unlock();
}

}
