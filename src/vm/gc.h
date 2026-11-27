#pragma once

#include <vector>

#include "value.h"

namespace Zeta {

class VM;

//=== Hash set for remembered_set_ ===
class PointerHashSet {
public:
    explicit PointerHashSet(size_t size) : size_(0), deleted_count_(0) {
        capacity_ = 1;
        while (capacity_ < size * 2) {
            capacity_ <<= 1;
        }
        data_.resize(capacity_, kEmpty);
    }

    void clear() {
        std::fill(data_.begin(), data_.end(), kEmpty);
        size_ = 0;
        deleted_count_ = 0;
    }

    bool contains(Object** ptr) const {
        if(ptr == nullptr) return false;
        size_t idx = hash(ptr) & (capacity_ - 1);
        while (data_[idx] != kEmpty) {
            if (data_[idx] == ptr) return true;
            idx = (idx + 1) & (capacity_ - 1);
        }
        return false;
    }

    void insert(Object** ptr) {
        if(ptr == nullptr) return;
        if ((size_ + deleted_count_) * 2 > capacity_) {
            rehash(capacity_ * 2);
        }
        size_t idx = hash(ptr) & (capacity_ - 1);
        size_t first_deleted = capacity_;
        while (data_[idx] != kEmpty) {
            if(data_[idx] == ptr) return;
            if(data_[idx] == kDeleted && first_deleted == capacity_) {
                first_deleted = idx;
            }
            idx = (idx + 1) & (capacity_ - 1);
        }
        if(first_deleted != capacity_) {
            idx = first_deleted;
            deleted_count_--;
        }
        data_[idx] = ptr;
        size_++;
    }

    void erase(Object** ptr) {
        if(ptr == nullptr) return;
        size_t idx = hash(ptr) & (capacity_ - 1);
        while (data_[idx] != kEmpty) {
            if (data_[idx] == ptr) {
                data_[idx] = kDeleted;
                size_--;
                deleted_count_++;
                return;
            }
            idx = (idx + 1) & (capacity_ - 1);
        }
    }

    size_t size() const {
        return size_;
    }

    bool empty() const {
        return size_ == 0;
    }

    template<typename F>
    void for_each(F f) const {
        for (const auto& p : data_) {
            if (p != kEmpty && p != kDeleted) {
                f(p);
            }
        }
    }

    template<typename F>
    void erase_if(F f) {
        for (size_t i = 0; i < capacity_; ++i) {
            Object** p = data_[i];
            if (p != kEmpty && p != kDeleted && f(p)) {
                data_[i] = kDeleted;
                size_--;
                deleted_count_++;
            }
        }
    }

private:
    std::vector<Object**> data_;
    size_t capacity_;
    size_t size_;
    size_t deleted_count_;

    inline static Object** const kEmpty = nullptr;
    inline static Object** const kDeleted = reinterpret_cast<Object**>(0x1);

    static size_t hash(void* ptr) {
        return reinterpret_cast<size_t>(ptr) >> 3; // 8-byte alignment
    }

    void rehash(size_t new_capacity) {
        std::vector<Object**> old_data = std::move(data_);
        size_t old_capacity = capacity_;

        capacity_ = new_capacity;
        data_.assign(capacity_, kEmpty);
        size_ = 0;
        deleted_count_ = 0;

        for (size_t i = 0; i < old_capacity; ++i) {
            Object** p = old_data[i];
            if (p != kEmpty && p != kDeleted) {
                size_t idx = hash(p) & (capacity_ - 1);
                while (data_[idx] != kEmpty) {
                    idx = (idx + 1) & (capacity_ - 1);
                }
                data_[idx] = p;
                size_++;
            }
        }
    }
};

// A stable-index lazy deletion array
class AdoptedArray {
public:
    AdoptedArray() = default;

    ~AdoptedArray() {
        for (auto& entry : entries_) {
            if (entry.data) {
                assert(entry.type != nullptr);
                entry.type->destroy(entry.data);
            }
        }
    }

    struct Entry {
        void* data = nullptr;
        NativeClass* type = nullptr;
        uint8_t mark = 0;
    };

    int add(void* data, NativeClass* type) {
        assert(data != nullptr && type != nullptr);
        if (free_indices_.empty()) {
            entries_.push_back({data, type, static_cast<uint8_t>(cur_mark_ - 1)});
            return static_cast<int>(entries_.size() - 1);
        } else {
            int idx = free_indices_.back();
            free_indices_.pop_back();
            entries_[idx] = {data, type, static_cast<uint8_t>(cur_mark_ - 1)};
            return idx;
        }
    }

    void mark(int index) {
        assert(index >= 0 && index < static_cast<int>(entries_.size()));
        assert(entries_[index].data != nullptr);
        ++entries_[index].mark;
    }

    void recycle() {
        for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
            auto& entry = entries_[i];
            if (entry.data && entry.mark != cur_mark_) {
                free_indices_.push_back(i);
                entry.type->destroy(entry.data);
                entry = {nullptr, nullptr, 0};
            }
        }
        ++cur_mark_;
    }

private:
    std::vector<Entry> entries_;
    std::vector<int> free_indices_;
    uint8_t cur_mark_ = 1;
};

//=== GC ===

/*

Generational collection strategy:
Young generation:
    Uses a copying collector split into an Eden area and a Survivor area. Objects are created
    in Eden; the Survivor area holds the objects that survived and is split into two halves,
    only one of which holds objects at a time. A minor GC copies the objects still alive in
    Eden and in the active Survivor half into the idle Survivor half.
Old generation:
    Uses a mark-compact collector.

The heap is 8-byte aligned.

Heap layout:
+------------------------+----------------+----------------+--------------------+
|         eden           |     from(to)   |     to(from)   |        old         |
+------------------------+----------------+----------------+--------------------+

Remarks:
 - Object* / T* cached on the C++ side:
   Any operation that may trigger a GC (allocation, Array::add, Map::rehash, ...) can
   invalidate cached pointers. When such an operation is crossed, it must be bracketed with
   lock()/unlock(), or bare pointers must not be cached at all: cache the Value* held by the
   root instead and re-read it after the collection.
   For example:
       Array* arr = POP();
       ......
       arr->add(POP());   // may GC internally, arr may have moved
       PUSH(arr->size);   // undefined behaviour
 - Member functions of Object subclasses (constructors included): whenever the body may
   trigger a GC and `this` is still used afterwards, the lock must be taken before the first
   possible GC and held until the last use of `this`.
 - The forwarding pointer of an object lives in its header (Object::forward_), pointing at the
   new location of the object; nullptr means "not forwarded".
 - Designed for 64-bit architectures; whether 32-bit works is doubtful.
*/

// fixed configuration
#define ZETA_GC_YOUNG_SCALE 1
#define ZETA_GC_OLD_SCALE 3
#define ZETA_GC_EDEN_SCALE 8
#define ZETA_GC_SURVIVOR_SCALE 2
#define ZETA_GC_AGE_THRESHOLD 10
#define ZETA_GC_BIG_OBJECT 512

class GC {
public:
    GC(VM* vm);
    ~GC();

    template<typename T, typename... Args>
    requires (std::is_base_of_v<Object, T> && !std::is_same_v<T, Block> && !std::is_same_v<T, Object>)
    T* allocate(Args&&... args) {
        Object* obj = allocate_impl(sizeof(T));
        init_header(obj);
        if (!locked_) {
            Value v(static_cast<T*>(obj));
            assert(newborn_ == nullptr);
            newborn_ = &v;
            new (obj) T(std::forward<Args>(args)...); // GC may be triggered when returning here
            newborn_ = nullptr;
            return static_cast<T*>(v.object_v);
        } else {
            return new (obj) T(std::forward<Args>(args)...); 
        }
    }

    Block* allocate_block(int size, Block::ElemType elem_type);

    template<typename T>
    requires (std::is_base_of_v<Object, T> && !std::is_same_v<T, Block> && !std::is_same_v<T, Object>)
    T* clone(const T* obj) {
        // NOTE: this function can only be called when the GC is locked.
        auto clone_block = [this](Block* block) -> Block* {
            Block* new_block = allocate_block(block->size(), block->elem_type());
            std::memcpy(new_block->data(), block->data(), block->size());
            switch (block->elem_type()) {
                case Block::ElemType::Array: {
                    Value* new_elem = (Value*)(new_block->data());
                    uint32_t capacity = new_block->size() / sizeof(Value);
                    for(uint32_t i = 0; i < capacity; i++){
                        if(new_elem[i].is_object()) {
                            write_barrier(new_block, &new_elem[i].object_v, clone(new_elem[i].object_v));
                        }
                    }
                    break;
                }
                case Block::ElemType::Map: {
                    Map::Entry* new_entries = (Map::Entry*)(new_block->data());
                    uint32_t capacity = new_block->size() / sizeof(Map::Entry);
                    for(uint32_t i = 0; i < capacity; i++){
                        if(new_entries[i].key != Map::kEmpty && new_entries[i].key != Map::kDeleted){
                            if (new_entries[i].key.is_object()) {
                                write_barrier(new_block, &new_entries[i].key.object_v, clone(new_entries[i].key.object_v));
                            }
                            if (new_entries[i].value.is_object()) {
                                write_barrier(new_block, &new_entries[i].value.object_v, clone(new_entries[i].value.object_v));
                            }
                        }
                    }
                    break;
                }
                case Block::ElemType::StrObj: break;
                default: assert(false); break;
            }
            return new_block;
        };

        lock();
        Object* new_obj = allocate_impl(sizeof(T));
        std::memcpy(new_obj, obj, sizeof(T));
        init_header(new_obj);
        if constexpr (std::is_same_v<T, Array>) {
            Array* new_array = static_cast<Array*>(new_obj);
            write_barrier(new_obj, (Object**)(&new_array->data_), clone_block(obj->data_));
        } else if constexpr (std::is_same_v<T, Map>) {
            Map* new_map = static_cast<Map*>(new_obj);
            write_barrier(new_obj, (Object**)(&new_map->data_), clone_block(obj->data_));
        } else if constexpr (std::is_same_v<T, Class>) {
            Class* new_class = static_cast<Class*>(new_obj);
            write_barrier(new_obj, (Object**)(&new_class->fields_), clone(obj->fields_));
            write_barrier(new_obj, (Object**)(&new_class->methods_), clone(obj->methods_));
        } else if constexpr (std::is_same_v<T, Instance>) {
            Instance* new_instance = static_cast<Instance*>(new_obj);
            write_barrier(new_obj, (Object**)(&new_instance->fields_), clone(obj->fields_));
        } else if constexpr (std::is_same_v<T, Iterator>) {
            // do nothing
        } else if constexpr (std::is_same_v<T, StrObj>) {
            StrObj* new_str = static_cast<StrObj*>(new_obj);
            write_barrier(new_obj, (Object**)(&new_str->data_), clone_block(obj->data_));
        } else if constexpr (std::is_same_v<T, UserData>) {
            // do nothing
            // TODO: 可考虑在 NativeClass 中提供一个 clone 方法.
        } else {
            static_assert(std::is_same_v<T, void>, "Unsupported type for GC::clone");
        }
        Value v(static_cast<T*>(new_obj));
        newborn_ = &v;
        unlock();
        newborn_ = nullptr;
        return static_cast<T*>(v.object_v);
    }

    Object* clone(Object* obj) {
        switch (obj->type()) {
            case Object::Type::Block: assert(false); 
            case Object::Type::Array: return clone(static_cast<Array*>(obj));
            case Object::Type::Map: return clone(static_cast<Map*>(obj));
            case Object::Type::Class: return clone(static_cast<Class*>(obj));
            case Object::Type::Instance: return clone(static_cast<Instance*>(obj));
            case Object::Type::Iterator: return clone(static_cast<Iterator*>(obj));
            case Object::Type::StrObj: return clone(static_cast<StrObj*>(obj));
            case Object::Type::UserData: return clone(static_cast<UserData*>(obj));
        }
        assert(false);
        return nullptr;
    }

    void write_barrier(Object* src, Object** field, Object* value); // must be called when src->field = value.
    void write_barrier(Object* src, Value* field, Value value);

    // NOTE: may trigger GC
    UserData* adopt(NativeClass* type, const Value* args, int argc);

    void lock(){
        ++locked_;
    }

    void unlock(){
        --locked_;
        if(locked_ == 0) {
            if(waiting_minor_gc_) {
                minor_gc();
                waiting_minor_gc_ = false;
            }
            if(waiting_full_gc_) {
                assert(!temp_.empty());
                full_gc();
                for(auto ptr : temp_) {
                    std::free(ptr);
                }
                temp_.clear();
                waiting_full_gc_ = false;
            }
        }
    }

private:
    VM* vm_;
    size_t max_heap_size_; // in bytes

    size_t heap_size_; // in bytes
    void* heap_;

    void* heap_end_;
    void* old_start_;
    void* old_end_;
    void* young_start_;
    void* young_end_;
    void* eden_start_;
    void* eden_end_;
    void* from_start_;
    void* from_end_;
    void* to_start_;
    void* to_end_;

    void* cur_eden_ptr_;
    void* cur_old_ptr_;
    void* cur_from_ptr_; // end of live objects in from-space (survivors after last minor GC)

    PointerHashSet remembered_set_; // the location of the field in old generation that points to young generation

    std::vector<void*> temp_; 
    int locked_ = false;
    bool waiting_minor_gc_ = false;
    bool waiting_full_gc_ = false;

    Value* newborn_ = nullptr; // point to the object that has just been allocated, but not yet returned to the caller

    uint32_t next_id_ = 1; // identity of the next allocated object

    AdoptedArray adopted_user_data_;

    void init_header(Object* obj);

    bool is_young(void* obj);
    bool is_old(void* obj);
    bool in_eden(void* obj);
    bool in_from(void* obj);
    bool in_to(void* obj);
    bool in_heap(void* ptr);
    bool in_temp(void* ptr);

    Object* allocate_impl(int size);
    Object* allocate_in_old(int size);
    bool grow_heap(size_t min_size);

    void minor_gc(); // for young generation
    void full_gc(); // for the entire heap
    
    template<typename F>
    requires std::is_invocable_v<F, Value&>
    void for_each_root(F&& f);

    static int size(const Object* obj);

    template<typename F>
    requires std::is_invocable_v<F, Object**>
    static void trace(Object* obj, F&& f);

};

}
