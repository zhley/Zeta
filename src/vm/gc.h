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

分代回收策略:
新生代:
    采用复制算法, 分Eden区和Survivor区. 对象在Eden区创建, Survivor区存放活下来的对象, 分两个半区, 只有一个半区存放对象.
    Minor GC时, 将Eden区和Survivor半区中存活的对象复制到空闲Survivor半区.
老年代:
    采用标记-压缩式算法.

堆区 8 字节对齐

堆区结构:
+------------------------+----------------+----------------+--------------------+
|         eden           |     from(to)   |     to(from)   |        old         |
+------------------------+----------------+----------------+--------------------+

备注:
 - C++ 侧缓存的 Object* / T*:
   任何可能触发 GC 的操作 (分配、Array::add、Map::rehash 等) 都可能使缓存指针失效.
   跨越这类操作时, 必须 lock()/unlock() 包住, 或不缓存裸指针、改为缓存根上的 Value* 并在 GC 后重读.
   例如:
       Array* arr = POP();
       ......
       arr->add(POP());   // 内部可能 GC, arr 可能已移动
       PUSH(arr->size);   // 未定义行为
 - Object 子类的成员函数(包括构造函数): 凡是体内可能触发 GC 且之后仍会使用 this 的,
   必须在第一次可能 GC 之前加锁, 并持有到对 this 的最后一次使用.
 - offset 为 0 的地方是 eden 区, 所以 forward 字段可以用 0 来表示无效.
 - 针对 64 位架构设计, 32 位能否正常运行存疑.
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
    requires (std::is_base_of_v<Object, T> && !std::is_same_v<T, Block>)
    T* allocate(Args&&... args) {
        Object* obj = allocate_impl(sizeof(T));
        obj->age_ = 0;
        obj->gc_word_.marked = false;
        obj->gc_word_.forward = 0;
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
    int max_heap_size_; // byte; -1 for unlimited

    int heap_size_;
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

    AdoptedArray adopted_user_data_;

    bool is_young(void* obj);
    bool is_old(void* obj);
    bool in_eden(void* obj);
    bool in_from(void* obj);
    bool in_to(void* obj);
    bool in_heap(void* ptr);
    bool in_temp(void* ptr);

    Object* allocate_impl(int size);
    Object* allocate_in_old(int size);
    bool grow_heap(int min_size);

    void minor_gc(); // for young generation
    void full_gc(); // for the entire heap
    
    template<typename F>
    requires std::is_invocable_v<F, Value&>
    void for_each_root(F&& f);
};

class GCLockGuard {
public:
    explicit GCLockGuard(GC* gc) : gc_(gc) {
        gc->lock();
    }
    ~GCLockGuard() noexcept(false) {
        // must ensure that there is no GCLockGuard object on any stack unwinding path of any exception, otherwise it may crash with double exceptions
        gc_->unlock();
    }

private:
    GC* gc_;
};

}
