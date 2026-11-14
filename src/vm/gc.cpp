#include "gc.h"

#include "vm.h"
#include "vm/value.h"

#include <cassert>

#if defined(__GNUC__) || defined(__clang__)
    #pragma GCC optimize("no-strict-aliasing")
#endif

namespace Zeta {

#define ALIGN8(size) (((size) + 7) & ~7)
#define HEAP_OFFSET(ptr) ((uint64_t)((char*)(ptr) - (char*)heap_))
#define HEAP_PTR(offset) ((void*)((char*)heap_ + (offset)))

GC::GC(VM* vm) : vm_(vm), remembered_set_(512) {
    max_heap_size_ = vm->config_.max_heap_size == -1 ? -1 : vm->config_.max_heap_size * 1024;
    heap_size_ = vm->config_.init_heap_size * 1024;
    heap_ = std::malloc(heap_size_);
    if (!heap_) {
        vm->report_error("Failed to allocate heap memory", VM::Error::Type::VMError);
        throw VMException(VMException::Type::OutOfMemory);
        return;
    }
    heap_end_ = static_cast<char*>(heap_) + heap_size_;
    int young_size = ALIGN8(heap_size_ * ZETA_GC_YOUNG_SCALE / (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE));
    int half_survivor_size = ALIGN8(young_size * ZETA_GC_SURVIVOR_SCALE / (ZETA_GC_EDEN_SCALE + ZETA_GC_SURVIVOR_SCALE) / 2);
    int eden_size = young_size - half_survivor_size * 2;
    young_start_ = heap_;
    young_end_ = static_cast<char*>(young_start_) + young_size;
    eden_start_ = young_start_;
    eden_end_ = static_cast<char*>(eden_start_) + eden_size;
    from_start_ = eden_end_;
    from_end_ = static_cast<char*>(from_start_) + half_survivor_size;
    to_start_ = from_end_;
    to_end_ = young_end_;
    old_start_ = young_end_;
    old_end_ = heap_end_;

    cur_eden_ptr_ = eden_start_;
    cur_old_ptr_ = old_start_;
    cur_from_ptr_ = from_start_;
}

GC::~GC() {
    std::free(heap_);
    if(!temp_.empty()) {
        for(auto ptr : temp_) {
            std::free(ptr);
        }
        temp_.clear();
    }
}

Block* GC::allocate_block(int size, Block::ElemType elem_type) {
    size = ALIGN8(size);
    Object* obj = allocate_impl(sizeof(Block) + size);
    obj->age_ = 0;
    obj->gc_word_.marked = false;
    obj->gc_word_.forward = 0;
    Block* block = new (obj) Block(size, elem_type);
    return block;
}

void GC::write_barrier(Object* src, Object** field, Object* value) {
    // if src or value is in temp, remembered_set_ is not needed, because full_gc will be triggered soon.
    if (is_old(src)) {
        if (is_young(value)) {
            remembered_set_.insert(field);
        } else if (is_young(*field)) {
            remembered_set_.erase(field);
        }
        // if (is_young(value)) {
        //     remembered_set_.insert(field);
        // } else {
        //     remembered_set_.erase(field);
        // }
    }
    *field = value;
}

void GC::write_barrier(Object* src, Value* field, Value value) {
    if (is_old(src)) {
        if(value.type == Value::Type::Object && is_young(value.ptr_value)) {
            remembered_set_.insert(&field->ptr_value);
        } else if(field->type == Value::Type::Object && is_young(field->ptr_value)) {
            remembered_set_.erase(&field->ptr_value);
        }
        // if(value.type == Value::Type::Object && is_young(value.ptr_value)) {
        //     remembered_set_.insert(&field->ptr_value);
        // } else {
        //     remembered_set_.erase(&field->ptr_value);
        // }
    }
    *field = value;
}

UserData* GC::adopt(NativeClass* type, const Value* args, int argc) {
    assert(type != nullptr);
    UserData* ud = allocate<UserData>();
    void* data = type->create(args, argc);
    if (!data) {
        vm_->report_error("Adopt: NativeClass::create() failed", VM::Error::Type::RuntimeError);
        return nullptr;
    }
    ud->type_ = type;
    ud->data_ = data;
    ud->index_ = adopted_user_data_.add(data, type);
    return ud;
}

bool GC::is_young(void* obj) {
    return obj >= young_start_ && obj < young_end_;
}

bool GC::is_old(void* obj) {
    return obj >= old_start_ && obj < old_end_;
}

bool GC::in_eden(void* obj) {
    return obj >= eden_start_ && obj < eden_end_;
}

bool GC::in_from(void* obj) {
    return obj >= from_start_ && obj < from_end_;
}

bool GC::in_to(void* obj) {
    return obj >= to_start_ && obj < to_end_;
}

bool GC::in_heap(void* ptr) {
    return ptr >= heap_ && ptr < heap_end_;
}

Object* GC::allocate_impl(int size) {
    // 8 bytes alignment
    size = ALIGN8(size);
    if(size > ZETA_GC_BIG_OBJECT) {
        // allocate in old generation
        return allocate_in_old(size);
    }
    // allocate in young generation
    void* ptr = cur_eden_ptr_;
    cur_eden_ptr_ = (char*)cur_eden_ptr_ + size;
    if(cur_eden_ptr_ > (char*)eden_end_) {
        if(locked_) {
            waiting_minor_gc_ = true;
            return allocate_in_old(size);
        } else{
            minor_gc();
            ptr = cur_eden_ptr_;
            cur_eden_ptr_ = (char*)(cur_eden_ptr_) + size;
            if(cur_eden_ptr_ > (char*)eden_end_) {
                cur_eden_ptr_ = (char*)(cur_eden_ptr_) - size; // undo the bump
                return allocate_in_old(size);
            }
        }
    }
    return (Object*)ptr;
}

Object* GC::allocate_in_old(int size) {
    void* ptr = cur_old_ptr_;
    cur_old_ptr_ = (char*)cur_old_ptr_ + size;
    if(cur_old_ptr_ > (char*)old_end_) {
        if(locked_){
            waiting_full_gc_ = true;
            cur_old_ptr_ = ptr;
            ptr = std::malloc(size);
            temp_.push_back(ptr);
        } else {
            full_gc();
            ptr = cur_old_ptr_;
            cur_old_ptr_ = (char*)cur_old_ptr_ + size;
            if(cur_old_ptr_ > (char*)old_end_) {
                cur_old_ptr_ = (char*)cur_old_ptr_ - size;
                if(!grow_heap(size * (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE) / ZETA_GC_OLD_SCALE)) {
                    vm_->report_error(std::format("Heap limit exceeded [current heap size: {} bytes, max heap size: {} bytes]", heap_size_, max_heap_size_), VM::Error::Type::VMError);
                    throw VMException(VMException::Type::HeapLimitExceeded);
                    return nullptr;
                }
                ptr = cur_old_ptr_;
                cur_old_ptr_ = (char*)cur_old_ptr_ + size;
                assert(cur_old_ptr_ <= (char*)old_end_);
            }
        }
    }
    return (Object*)ptr;
}

// min_size: the minimum size to grow.
// only called after full_gc().
bool GC::grow_heap(int min_size) {
    min_size = ALIGN8(min_size);
    bool unlimited = (max_heap_size_ == -1);
    if(!unlimited && heap_size_ >= max_heap_size_) {
        return false;
    }
    int new_size = heap_size_ * 2;
    if(new_size < heap_size_ + min_size) {
        new_size = heap_size_ + min_size + 1024 * 1024; // at least 1 MiB more
    }
    if(!unlimited && new_size > max_heap_size_) {
        new_size = max_heap_size_;
    }
    if(new_size < heap_size_ + min_size) {
        return false;
    }

    new_size = ALIGN8(new_size);
    // all survivors are in old generation.
    void* new_heap = std::malloc(new_size);
    if (!new_heap) throw VMException(VMException::Type::OutOfMemory);
    int new_young_size = ALIGN8(new_size * ZETA_GC_YOUNG_SCALE / (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE));
    char* new_old_start = (char*)new_heap + new_young_size;
    int offset = (char*)new_old_start - (char*)old_start_;
    char* ptr = (char*)old_start_;
    while(ptr < (char*)cur_old_ptr_) {
        Object* obj = (Object*)ptr;
        obj->trace([&offset](Object** child){
            assert(*child != nullptr);
            *child = (Object*)((char*)(*child) + offset);
        });
        ptr += obj->size();
    }
    for_each_root([this, &offset](Value& v){
        if(v.type == Value::Type::Object) {
            assert(is_old(v.ptr_value));
            v.ptr_value = (Object*)((char*)v.ptr_value + offset);
        }
    });
    assert(remembered_set_.empty());
    int total_old_size = (char*)cur_old_ptr_ - (char*)old_start_;
    std::memcpy(new_old_start, old_start_, total_old_size);
    std::free(heap_);
    int new_half_survivor_size = ALIGN8(new_young_size * ZETA_GC_SURVIVOR_SCALE / (ZETA_GC_EDEN_SCALE + ZETA_GC_SURVIVOR_SCALE) / 2);
    int new_eden_size = new_young_size - new_half_survivor_size * 2;
    heap_size_ = new_size;
    heap_ = new_heap;
    heap_end_ = (char*)heap_ + heap_size_;
    young_start_ = heap_;
    young_end_ = (char*)young_start_ + new_young_size;
    eden_start_ = young_start_;
    eden_end_ = (char*)eden_start_ + new_eden_size;
    from_start_ = eden_end_;
    from_end_ = (char*)from_start_ + new_half_survivor_size;
    to_start_ = from_end_;
    to_end_ = young_end_;
    old_start_ = young_end_;
    old_end_ = heap_end_;

    cur_eden_ptr_ = eden_start_;
    cur_old_ptr_ = (char*)old_start_ + total_old_size;
    cur_from_ptr_ = from_start_;
    return true;
}

void GC::minor_gc() {
    // std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();

    assert(!locked_);
    std::vector<Object*> worklist;
    // get root
    std::vector<Object**> roots;
    for_each_root([this, &roots, &worklist](Value& v){
        if(v.type == Value::Type::Object && is_young(v.ptr_value)) {
            roots.push_back(&v.ptr_value);
        }
    });

    // mark and copy
    for(auto& root: roots) {
        if(!(*root)->gc_word_.marked) {
            (*root)->gc_word_.marked = true;
            worklist.push_back(*root);
        }
    }
    remembered_set_.for_each([this, &worklist](Object** field){
        if(!(*field)->gc_word_.marked) {
            assert(is_young(*field));
            (*field)->gc_word_.marked = true;
            worklist.push_back(*field);
        }
    });
    
    int p = 0;
    char* to_ptr = (char*)to_start_;
    char* prev_old_ptr = (char*)cur_old_ptr_;
    bool overflow = false;
    while(p < worklist.size()) {
        Object* obj = worklist[p];
        int size = obj->size();
        obj->age_++;

        char* target_ptr;
        if(obj->age_ < ZETA_GC_AGE_THRESHOLD && to_ptr + size <= (char*)to_end_) {
            target_ptr = to_ptr;
            to_ptr += size;
        } else {
            target_ptr = (char*)cur_old_ptr_;
            cur_old_ptr_ = (char*)cur_old_ptr_ + size;
            if(cur_old_ptr_ > (char*)old_end_) {
                cur_old_ptr_ = target_ptr; // undo the bump
                overflow = true;
                break;
            }
        }
        // copy to to-space / old generation
        Object* new_obj = (Object*)target_ptr;
        std::memcpy(new_obj, obj, size);
        obj->gc_word_.forward = HEAP_OFFSET(new_obj);
        obj->trace([&worklist, this, &new_obj](Object** child){
            if(is_young(*child) && !(*child)->gc_word_.marked) {
                (*child)->gc_word_.marked = true;
                worklist.push_back(*child);
            }
        });

        p++;
    }
    if(overflow) {
        // clear marked and forward for worklist
        cur_old_ptr_ = prev_old_ptr;
        for(int i = 0; i < worklist.size(); ++i) {
            worklist[i]->gc_word_.marked = false;
            worklist[i]->gc_word_.forward = 0;
        }
        full_gc();
        return;
    }

    // update references
    for(auto& root: roots) {
        assert((*root)->gc_word_.forward);
        *root = (Object*)HEAP_PTR((*root)->gc_word_.forward);
    }
    remembered_set_.for_each([this](Object** field){
        assert((*field)->gc_word_.forward);
        *field = (Object*)HEAP_PTR((*field)->gc_word_.forward);
    });
    remembered_set_.erase_if([this](Object** field){
        return !is_young(*field);
    });
    char* to_end_ptr = to_ptr;
    char* scan = static_cast<char*>(to_start_);
    while(scan < to_end_ptr) {
        Object* obj = (Object*)scan;
        obj->trace([this](Object** child){
            if(is_young(*child)) {
                assert((*child)->gc_word_.forward);
                *child = (Object*)HEAP_PTR((*child)->gc_word_.forward);
            }
        });
        obj->gc_word_.marked = false;
        obj->gc_word_.forward = 0;
        scan += obj->size();
    }
    scan = prev_old_ptr;
    while(scan < (char*)cur_old_ptr_) {
        Object* obj = (Object*)scan;
        obj->trace([this](Object** child){
            if(is_young(*child)) {
                assert((*child)->gc_word_.forward);
                *child = (Object*)HEAP_PTR((*child)->gc_word_.forward);
                if (is_young(*child)) {
                    remembered_set_.insert(child);
                }
            }
        });
        obj->gc_word_.marked = false;
        obj->gc_word_.forward = 0;
        scan += obj->size();
    }

    // swap from and to
    std::swap(from_start_, to_start_);
    std::swap(from_end_, to_end_);
    cur_eden_ptr_ = eden_start_;
    cur_from_ptr_ = to_end_ptr;

    // std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();
    // std::chrono::duration<double, std::milli> duration = t1 - t0;
    // std::cerr << "Minor GC took " << duration.count() << " ms" << std::endl;
}

// recycle the entire heap.
void GC::full_gc(){
    // std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();

    assert(!locked_);
    std::vector<Object*> worklist;
    std::vector<Object**> roots;

    // collect and mark
    for_each_root([&roots, &worklist](Value& v){
        if(v.type == Value::Type::Object) {
            roots.push_back(&v.ptr_value);
            if(!v.ptr_value->gc_word_.marked) {
                v.ptr_value->gc_word_.marked = true;
                worklist.push_back(v.ptr_value);
            }
        }
    });
    int p = 0;
    while(p < worklist.size()){
        Object* obj = worklist[p];
        obj->trace([&worklist](Object** child){
            assert(*child);
            if(!(*child)->gc_word_.marked){
                (*child)->gc_word_.marked = true;
                worklist.push_back(*child);
            }
        });
        // mark adopted UserData
        if (obj->type() == Object::Type::UserData) {
            UserData* ud = static_cast<UserData*>(obj);
            if(ud->is_adopted()) {
                adopted_user_data_.mark(ud->index_);
            }
        }
        p++;
    }

    adopted_user_data_.recycle();

    // set forwarding
    // sort: old - young - temp
    std::sort(worklist.begin(), worklist.end(), [this](Object* a, Object* b){
        if(in_heap(a) && !in_heap(b)) return true;
        if(!in_heap(a) && in_heap(b)) return false;
        if(is_old(a) && is_young(b)) return true;
        if(is_young(a) && is_old(b)) return false;
        return a < b;
    });
    int total_size = 0;
    for(auto& obj : worklist){
        total_size += obj->size();
    }
    void* prev_heap = heap_;
    if((char*)old_start_ + total_size > (char*)old_end_){
        // grow heap
        int min_size = ALIGN8(total_size * (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE) / ZETA_GC_OLD_SCALE);
        bool unlimited = (max_heap_size_ == -1);
        if(!unlimited && heap_size_ >= max_heap_size_) {
            vm_->report_error(std::format("Heap limit exceeded [current heap size: {} bytes, max heap size: {} bytes]", heap_size_, max_heap_size_), VM::Error::Type::VMError);
            throw VMException(VMException::Type::HeapLimitExceeded);
            return;
        }
        int new_size = heap_size_ * 2;
        if(new_size < heap_size_ + min_size) {
            new_size = heap_size_ + min_size + 1024 * 1024; // at least 1 MiB more
        }
        if(!unlimited && new_size > max_heap_size_) {
            new_size = max_heap_size_;
        }
        if(new_size < heap_size_ + min_size) {
            vm_->report_error(std::format("Heap limit exceeded [current heap size: {} bytes, max heap size: {} bytes]", heap_size_, max_heap_size_), VM::Error::Type::VMError);
            throw VMException(VMException::Type::HeapLimitExceeded);
            return;
        }
        void* new_heap = std::malloc(new_size);
        if (!new_heap) {
            vm_->report_error("Out of memory", VM::Error::Type::VMError);
            throw VMException(VMException::Type::OutOfMemory);
        }
        int new_young_size = ALIGN8(new_size * ZETA_GC_YOUNG_SCALE / (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE));
        int new_half_survivor_size = ALIGN8(new_young_size * ZETA_GC_SURVIVOR_SCALE / (ZETA_GC_EDEN_SCALE + ZETA_GC_SURVIVOR_SCALE) / 2);
        int new_eden_size = new_young_size - new_half_survivor_size * 2;
        heap_size_ = new_size;
        heap_ = new_heap;
        heap_end_ = (char*)heap_ + heap_size_;
        young_start_ = heap_;
        young_end_ = (char*)young_start_ + new_young_size;
        eden_start_ = young_start_;
        eden_end_ = (char*)eden_start_ + new_eden_size;
        from_start_ = eden_end_;
        from_end_ = (char*)from_start_ + new_half_survivor_size;
        to_start_ = from_end_;
        to_end_ = young_end_;
        old_start_ = young_end_;
        old_end_ = heap_end_;
    }
    char* compact_ptr = (char*)old_start_;
    for(auto& obj : worklist){
        int size = obj->size();
        obj->gc_word_.forward = HEAP_OFFSET(compact_ptr);
        compact_ptr += size;
    }

    // update references
    for(auto& root : roots){
        *root = (Object*)HEAP_PTR((*root)->gc_word_.forward);
    }
    for(auto& obj : worklist){
        obj->trace([this](Object** child){
            *child = (Object*)HEAP_PTR((*child)->gc_word_.forward);
        });
    }

    // compact
    for(auto& obj : worklist){
        Object* new_obj = (Object*)HEAP_PTR(obj->gc_word_.forward);
        std::memmove(new_obj, obj, obj->size());
        new_obj->gc_word_.marked = false;
        new_obj->gc_word_.forward = 0;
    }

    cur_old_ptr_ = compact_ptr;
    cur_eden_ptr_ = eden_start_;
    cur_from_ptr_ = from_start_;
    remembered_set_.clear();

    if(prev_heap != heap_) {
        std::free(prev_heap);
    }

    // std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();
    // std::chrono::duration<double, std::milli> duration = t1 - t0;
    // std::cerr << "Full GC took " << duration.count() << " ms" << std::endl;
}

template<typename F>
requires std::is_invocable_v<F, Value&>
void GC::for_each_root(F&& f) {
    for(auto& routine : vm_->routines_) {
        for(auto& const_val : routine->constants) {
            f(const_val);
        }
    }
    for(auto& gv : vm_->global_) {
        f(gv);
    }
    for(auto& frame : vm_->stack_frames_) {
        for(Value* ptr = frame.base; ptr < frame.top; ++ptr) {
            f(*ptr);
        }
    }
    for(auto& tmp_root : vm_->temp_roots_) {
        f(*tmp_root);
    }
    if(newborn_) {
        f(*newborn_);
    }
}

}
