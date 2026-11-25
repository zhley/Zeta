#include "gc.h"

#include <cassert>

#include "vm.h"
#include "vm/value.h"

#if defined(__GNUC__) || defined(__clang__)
    #pragma GCC optimize("no-strict-aliasing")
#endif

namespace Zeta {

#define ALIGN8(size) (((size) + 7) & ~7)
#define HEAP_OFFSET(ptr) ((uint32_t)(((char*)(ptr) - (char*)heap_) >> 3))
#define HEAP_PTR(offset) ((void*)((char*)heap_ + ((size_t)offset << 3)))

GC::GC(VM* vm) : vm_(vm), remembered_set_(512) {
    max_heap_size_ = static_cast<size_t>(vm->config_.max_heap_size) * 1024;
    heap_size_ = static_cast<size_t>(vm->config_.init_heap_size) * 1024;
    heap_ = std::malloc(heap_size_);
    if (!heap_) {
        throw FatalException(FatalException::Type::OutOfMemory);
        return;
    }
    heap_end_ = static_cast<char*>(heap_) + heap_size_;
    size_t young_size = ALIGN8(heap_size_ * ZETA_GC_YOUNG_SCALE / (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE));
    size_t half_survivor_size = ALIGN8(young_size * ZETA_GC_SURVIVOR_SCALE / (ZETA_GC_EDEN_SCALE + ZETA_GC_SURVIVOR_SCALE) / 2);
    size_t eden_size = young_size - half_survivor_size * 2;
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
    obj->marked_ = false;
    obj->forward_ = 0;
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
        if(value.is_object() && is_young(value.object_v)) {
            remembered_set_.insert(&field->object_v);
        } else if(field->is_object() && is_young(field->object_v)) {
            remembered_set_.erase(&field->object_v);
        }
        // if(value.is_object() && is_young(value.object_v)) {
        //     remembered_set_.insert(&field->object_v);
        // } else {
        //     remembered_set_.erase(&field->object_v);
        // }
    }
    *field = value;
}

UserData* GC::adopt(NativeClass* type, const Value* args, int argc) {
    assert(type != nullptr);
    UserData* ud = allocate<UserData>();
    void* data = type->create(args, argc);
    assert(data != nullptr);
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
                    throw FatalException(FatalException::Type::HeapLimitExceeded);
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
bool GC::grow_heap(size_t min_size) {
    min_size = ALIGN8(min_size);
    if(heap_size_ >= max_heap_size_) {
        return false;
    }
    size_t new_size = heap_size_ * 2;
    if(new_size < heap_size_ + min_size) {
        new_size = heap_size_ + min_size + 1024 * 1024; // at least 1 MiB more
    }
    if(new_size > max_heap_size_) {
        new_size = max_heap_size_;
    }
    if(new_size < heap_size_ + min_size) {
        return false;
    }

    new_size = ALIGN8(new_size);
    // all survivors are in old generation.
    void* new_heap = std::malloc(new_size);
    if (!new_heap) throw FatalException(FatalException::Type::OutOfMemory);
    size_t new_young_size = ALIGN8(new_size * ZETA_GC_YOUNG_SCALE / (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE));
    char* new_old_start = (char*)new_heap + new_young_size;
    ptrdiff_t offset = (char*)new_old_start - (char*)old_start_;
    char* ptr = (char*)old_start_;
    while(ptr < (char*)cur_old_ptr_) {
        Object* obj = (Object*)ptr;
        trace(obj, [&offset](Object** child){
            assert(*child != nullptr);
            *child = (Object*)((char*)(*child) + offset);
        });
        ptr += size(obj);
    }
    for_each_root([this, &offset](Value& v){
        if(v.is_object()) {
            assert(is_old(v.object_v));
            v.object_v = (Object*)((char*)v.object_v + offset);
        }
    });
    assert(remembered_set_.empty());
    size_t total_old_size = static_cast<size_t>((char*)cur_old_ptr_ - (char*)old_start_);
    std::memcpy(new_old_start, old_start_, total_old_size);
    std::free(heap_);
    size_t new_half_survivor_size = ALIGN8(new_young_size * ZETA_GC_SURVIVOR_SCALE / (ZETA_GC_EDEN_SCALE + ZETA_GC_SURVIVOR_SCALE) / 2);
    size_t new_eden_size = new_young_size - new_half_survivor_size * 2;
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
        if(v.is_object() && is_young(v.object_v)) {
            roots.push_back(&v.object_v);
        }
    });

    // mark and copy
    for(auto& root: roots) {
        if(!(*root)->marked_) {
            (*root)->marked_ = true;
            worklist.push_back(*root);
        }
    }
    remembered_set_.for_each([this, &worklist](Object** field){
        if(!(*field)->marked_) {
            assert(is_young(*field));
            (*field)->marked_ = true;
            worklist.push_back(*field);
        }
    });
    
    int p = 0;
    char* to_ptr = (char*)to_start_;
    char* prev_old_ptr = (char*)cur_old_ptr_;
    bool overflow = false;
    while(p < worklist.size()) {
        Object* obj = worklist[p];
        int obj_size = size(obj);
        obj->age_++;

        char* target_ptr;
        if(obj->age_ < ZETA_GC_AGE_THRESHOLD && to_ptr + obj_size <= (char*)to_end_) {
            target_ptr = to_ptr;
            to_ptr += obj_size;
        } else {
            target_ptr = (char*)cur_old_ptr_;
            cur_old_ptr_ = (char*)cur_old_ptr_ + obj_size;
            if(cur_old_ptr_ > (char*)old_end_) {
                cur_old_ptr_ = target_ptr; // undo the bump
                overflow = true;
                break;
            }
        }
        // copy to to-space / old generation
        Object* new_obj = (Object*)target_ptr;
        std::memcpy(new_obj, obj, obj_size);
        obj->forward_ = HEAP_OFFSET(new_obj);
        trace(obj, [&worklist, this, &new_obj](Object** child){
            if(is_young(*child) && !(*child)->marked_) {
                (*child)->marked_ = true;
                worklist.push_back(*child);
            }
        });

        p++;
    }
    if(overflow) {
        // clear marked and forward for worklist
        cur_old_ptr_ = prev_old_ptr;
        for(int i = 0; i < worklist.size(); ++i) {
            worklist[i]->marked_ = false;
            worklist[i]->forward_ = 0;
        }
        full_gc();
        return;
    }

    // update references
    for(auto& root: roots) {
        assert((*root)->forward_);
        *root = (Object*)HEAP_PTR((*root)->forward_);
    }
    remembered_set_.for_each([this](Object** field){
        assert((*field)->forward_);
        *field = (Object*)HEAP_PTR((*field)->forward_);
    });
    remembered_set_.erase_if([this](Object** field){
        return !is_young(*field);
    });
    char* to_end_ptr = to_ptr;
    char* scan = static_cast<char*>(to_start_);
    while(scan < to_end_ptr) {
        Object* obj = (Object*)scan;
        trace(obj, [this](Object** child){
            if(is_young(*child)) {
                assert((*child)->forward_);
                *child = (Object*)HEAP_PTR((*child)->forward_);
            }
        });
        obj->marked_ = false;
        obj->forward_ = 0;
        scan += size(obj);
    }
    scan = prev_old_ptr;
    while(scan < (char*)cur_old_ptr_) {
        Object* obj = (Object*)scan;
        trace(obj, [this](Object** child){
            if(is_young(*child)) {
                assert((*child)->forward_);
                *child = (Object*)HEAP_PTR((*child)->forward_);
                if (is_young(*child)) {
                    remembered_set_.insert(child);
                }
            }
        });
        obj->marked_ = false;
        obj->forward_ = 0;
        scan += size(obj);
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
        if(v.is_object()) {
            roots.push_back(&v.object_v);
            if(!v.object_v->marked_) {
                v.object_v->marked_ = true;
                worklist.push_back(v.object_v);
            }
        }
    });
    int p = 0;
    while(p < worklist.size()){
        Object* obj = worklist[p];
        trace(obj, [&worklist](Object** child){
            assert(*child);
            if(!(*child)->marked_){
                (*child)->marked_ = true;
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
    size_t total_size = 0;
    for(auto& obj : worklist){
        total_size += size(obj);
    }
    void* prev_heap = heap_;
    if((char*)old_start_ + total_size > (char*)old_end_){
        // grow heap
        size_t min_size = ALIGN8(total_size * (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE) / ZETA_GC_OLD_SCALE);
        if(heap_size_ >= max_heap_size_) {
            throw FatalException(FatalException::Type::HeapLimitExceeded);
            return;
        }
        size_t new_size = heap_size_ * 2;
        if(new_size < heap_size_ + min_size) {
            new_size = heap_size_ + min_size + 1024 * 1024; // at least 1 MiB more
        }
        if(new_size > max_heap_size_) {
            new_size = max_heap_size_;
        }
        if(new_size < heap_size_ + min_size) {
            throw FatalException(FatalException::Type::HeapLimitExceeded);
            return;
        }
        void* new_heap = std::malloc(new_size);
        if (!new_heap) {
            throw FatalException(FatalException::Type::OutOfMemory);
        }
        size_t new_young_size = ALIGN8(new_size * ZETA_GC_YOUNG_SCALE / (ZETA_GC_YOUNG_SCALE + ZETA_GC_OLD_SCALE));
        size_t new_half_survivor_size = ALIGN8(new_young_size * ZETA_GC_SURVIVOR_SCALE / (ZETA_GC_EDEN_SCALE + ZETA_GC_SURVIVOR_SCALE) / 2);
        size_t new_eden_size = new_young_size - new_half_survivor_size * 2;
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
        obj->forward_ = HEAP_OFFSET(compact_ptr);
        compact_ptr += size(obj);
    }

    // update references
    for(auto& root : roots){
        *root = (Object*)HEAP_PTR((*root)->forward_);
    }
    for(auto& obj : worklist){
        trace(obj, [this](Object** child){
            *child = (Object*)HEAP_PTR((*child)->forward_);
        });
    }

    // compact
    for(auto& obj : worklist){
        Object* new_obj = (Object*)HEAP_PTR(obj->forward_);
        std::memmove(new_obj, obj, size(obj));
        new_obj->marked_ = false;
        new_obj->forward_ = 0;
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

int GC::size(const Object* obj) {
    switch (obj->type()) {
        case Object::Type::Block:       return static_cast<const Block*>(obj)->size() + sizeof(Block);
        case Object::Type::Array:       return sizeof(Array);
        case Object::Type::Map:         return sizeof(Map);
        case Object::Type::Class:       return sizeof(Class);
        case Object::Type::Instance:    return sizeof(Instance);
        case Object::Type::Iterator:    return sizeof(Iterator);
        case Object::Type::StrObj:      return sizeof(StrObj);
        case Object::Type::UserData:    return sizeof(UserData);
    }
    assert(false);
    return 0;
}

// nullptr should not be traced.
template<typename F>
requires std::is_invocable_v<F, Object**>
void GC::trace(Object* obj, F&& f) {
    switch (obj->type()) {
        case Object::Type::Block: {
            Block* blk = static_cast<Block*>(obj);
            switch (blk->elem_type()) {
                case Block::ElemType::Array: {
                    Value* elem = (Value*)(blk->data());
                    uint32_t capacity = blk->size() / sizeof(Value);
                    for(uint32_t i = 0; i < capacity; i++){
                        if(elem[i].is_object()){
                            f(&elem[i].object_v);
                        }
                    }
                    break;
                }
                case Block::ElemType::Map: {
                    Map::Entry* entries = (Map::Entry*)(blk->data());
                    uint32_t capacity = blk->size() / sizeof(Map::Entry);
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
            Array* arr = static_cast<Array*>(obj);
            f((Object**)(&(arr->data_)));
            break;
        }
        case Object::Type::Map: {
            Map* map = static_cast<Map*>(obj);
            f((Object**)(&(map->data_)));
            break;
        }
        case Object::Type::Class: {
            Class* cls = static_cast<Class*>(obj);
            if(cls->base_) {
                f((Object**)(&cls->base_));
            }
            f((Object**)(&(cls->fields_)));
            f((Object**)(&(cls->methods_)));
            break;
        }
        case Object::Type::Instance: {
            Instance* instance = static_cast<Instance*>(obj);
            f((Object**)(&(instance->cls_)));
            f((Object**)(&(instance->fields_)));
            break;
        }
        case Object::Type::Iterator: {
            Iterator* iter = static_cast<Iterator*>(obj);
            f(&(iter->container_));
            break;
        }
        case Object::Type::StrObj: {
            StrObj* str_obj = static_cast<StrObj*>(obj);
            f((Object**)(&(str_obj->data_)));
            break;
        }
        case Object::Type::UserData: break;
    }
}

}
