#include "translate.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "bytecode.h"
#include "ast.h"
#include "error.h"

// TODO: 需要做优化

// NOTE: A module alias and a global symbol name may collide; in that case the module alias
// takes precedence.

// TODO: 构造函数就是将类名作为函数名进行调用, 返回一个实例; 放到运行期处理: 遇到函数调用, 发现栈顶是类, 则调用方法表中的构造函数.
// 函数都会返回一个值, 没有返回值的函数自动返回 Null. 构造函数显式返回this, 否则构造出的实例可能保存不下来, 编译器暂时不做检查.
// 为运行期实现的方便, 每个函数生成的字节码最后一个指令一定是Ret指令, 栈顶为Null, 保证函数返回

// TODO: 加入警告

// TODO: 检查代码生成策略是否保证了栈平衡

// TODO: 加入格式化字符串支持, 比如 println(f"Hello, {name}!")

namespace Zeta {

void ScopeManager::enter_scope() {
    scopes_.push_back(std::make_unique<Scope>());
    saved_next_indices_.push_back(next_index_);
}

void ScopeManager::exit_scope() {
    if (!scopes_.empty()) {
        scopes_.pop_back();
        next_index_ = saved_next_indices_.back();
        saved_next_indices_.pop_back();
    }
}

uint32_t ScopeManager::declare(const std::string& name, bool is_mutable) {
    if (scopes_.empty()) {
        return -1; // No scope to declare in
    }
    Scope* current_scope = scopes_.back().get();
    if (current_scope->symbols.find(name) != current_scope->symbols.end()) {
        return -1; // Symbol already declared in this scope
    }
    uint32_t index = next_index_++;
    current_scope->symbols[name] = {index, is_mutable};
    if (index > max_index_) {
        max_index_ = index;
    }
    return index;
}

const ScopeManager::Scope::Sym* ScopeManager::resolve(const std::string& name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        const Scope* scope = it->get();
        auto sym_it = scope->symbols.find(name);
        if (sym_it != scope->symbols.end()) {
            return &sym_it->second;
        }
    }
    return nullptr; // Not found
}

void ScopeManager::reset(){
    scopes_.clear();
    saved_next_indices_.clear();
    next_index_ = 0;
    max_index_ = 0;
}

std::unique_ptr<Module> Translator::translate(AST::Program* program) {
    module_ = new Module();
    program->accept(*this);
    return std::unique_ptr<Module>(module_);
}

void Translator::visit(AST::Program& program) {
    for (auto& import : program.imports) {
        import->accept(*this);
    }
    for(auto& dec : program.decs) {
        switch(dec->type) {
            case AST::Dec::DecType::Var:
                module_->global_syms[static_cast<AST::VarDec*>(dec.get())->name] = {};
                break;
            case AST::Dec::DecType::Func:
                module_->global_syms[static_cast<AST::FuncDec*>(dec.get())->name] = {};
                break;
            case AST::Dec::DecType::Class:
                module_->global_syms[static_cast<AST::ClassDec*>(dec.get())->name] = {};
                break;
            default:
                assert(false);
        }
    }
    for (auto& dec : program.decs) {
        dec->accept(*this);
    }
}

void Translator::visit(AST::Import& import) {
    if(!import.alias.empty()){
        if(alias_to_module_.find(import.alias) != alias_to_module_.end()){
            REPORT_SEMANTIC_ERROR(import.line, import.column, "Duplicate alias '{}'", import.alias);
        }
        alias_to_module_[import.alias] = import.path;
    }
    if(std::find(module_->imports.begin(), module_->imports.end(), import.path) != module_->imports.end()){
        REPORT_SEMANTIC_ERROR(import.line, import.column, "Redundant import '{}'", import.path);
    } else {
        module_->imports.push_back(import.path);
    }
}

void Translator::visit(AST::VarDec& var_dec) {
    if(!cur_func_){
        auto& var_sym = module_->global_syms[var_dec.name];
        if(var_sym.valid){
            REPORT_SEMANTIC_ERROR(var_dec.line, var_dec.column, "Duplicate global variable '{}'", var_dec.name);
        }
        var_sym.valid = true;
        var_sym.is_mutable = var_dec.is_mutable;
        std::unique_ptr<CompileValue> value = nullptr;
        if(var_dec.init){
            if(var_dec.init->type == AST::Exp::ExpType::Literal){
                value = get_value(static_cast<AST::LiteralExp*>(var_dec.init.get()));
            }else{
                REPORT_SEMANTIC_ERROR(var_dec.line, var_dec.column, "Initializer for global variable '{}' must be a constant expression", var_dec.name);
            }
        }
        var_sym.init_value = value ? std::move(*value) : CompileValue();
    } else {
        int index = cur_func_->scope_mgr.declare(var_dec.name, var_dec.is_mutable);
        if(index == -1){
            REPORT_SEMANTIC_ERROR(var_dec.line, var_dec.column, "Duplicate local variable '{}'", var_dec.name);
        }
        if(var_dec.init){
            var_dec.init->accept(*this);
            push_opcode(Opcode::StoreVar);
            push_4b(index);
        }
        // vm will initialize all local variables to Null.
    }
}

void Translator::visit(AST::FuncDec& func_dec) {
    auto& func_sym = module_->global_syms[func_dec.name];
    if(find_builtin(func_dec.name)){
        REPORT_SEMANTIC_ERROR(func_dec.line, func_dec.column, "Function name '{}' conflicts with a built-in function", func_dec.name);
    }
    if(func_sym.valid){
        REPORT_SEMANTIC_ERROR(func_dec.line, func_dec.column, "Duplicate global function '{}'", func_dec.name);
    }
    func_sym.valid = true;
    func_sym.is_mutable = false;
    uint32_t proto_idx = compile_function_proto(func_dec.params, func_dec.body.get(), false);
    func_sym.init_value = CompileValue(new CompileFunction{proto_idx});
}

void Translator::visit(AST::ClassDec& class_dec) {
    auto& class_sym = module_->global_syms[class_dec.name];
    if(class_sym.valid){
        REPORT_SEMANTIC_ERROR(class_dec.line, class_dec.column, "Duplicate global class '{}'", class_dec.name);
    }
    class_sym.valid = true;
    class_sym.is_mutable = false;
    CompileClass* compile_class = new CompileClass();
    compile_class->name = class_dec.name;
    compile_class->base.second = class_dec.base.second;
    if(!class_dec.base.first.empty()){
        auto it = alias_to_module_.find(class_dec.base.first);
        if(it == alias_to_module_.end()){
            REPORT_SEMANTIC_ERROR(class_dec.line, class_dec.column, "Unknown module alias '{}'", class_dec.base.first);
        }
        compile_class->base.first = it->second;
    }
    for(auto& member : class_dec.members){
        if(member->type == AST::Dec::DecType::Var){
            auto* var_dec = static_cast<AST::VarDec*>(member.get());
            std::unique_ptr<CompileValue> value = nullptr;
            if(!var_dec->is_mutable){
                REPORT_SEMANTIC_ERROR(var_dec->line, var_dec->column, "Instance variable '{}' in class '{}' must be mutable (use 'var' instead of 'let')", var_dec->name, class_dec.name);
            }
            if(var_dec->init){
                if(var_dec->init->type == AST::Exp::ExpType::Literal){
                    value = get_value(static_cast<AST::LiteralExp*>(var_dec->init.get()));
                }else{
                    REPORT_SEMANTIC_ERROR(var_dec->line, var_dec->column, "Initializer for instance variable '{}' in class '{}' must be a constant expression", var_dec->name, class_dec.name);
                }
            }
            if(compile_class->fields.find(var_dec->name) != compile_class->fields.end()){
                REPORT_SEMANTIC_ERROR(var_dec->line, var_dec->column, "Duplicate instance member '{}' in class '{}'", var_dec->name, class_dec.name);
            }
            compile_class->fields[var_dec->name] = value ? std::move(*value) : CompileValue();
        } else if(member->type == AST::Dec::DecType::Func){
            auto* func_dec = static_cast<AST::FuncDec*>(member.get());
            uint32_t proto_idx = compile_function_proto(func_dec->params, func_dec->body.get(), true);
            if(compile_class->methods.find(func_dec->name) != compile_class->methods.end()){
                REPORT_SEMANTIC_ERROR(func_dec->line, func_dec->column, "Duplicate instance member '{}' in class '{}'", func_dec->name, class_dec.name);
            }
            compile_class->methods[func_dec->name] = CompileFunction{proto_idx};
        } else {
            REPORT_SEMANTIC_ERROR(member->line, member->column, "Invalid instance member in class '{}'", class_dec.name);
        }
    }
    class_sym.init_value = CompileValue(compile_class);
}

void Translator::visit(AST::BlockStmt& block_stmt) {
    record_lineno(block_stmt.line);
    if(block_stmt.is_func_body){
        for(auto& stmt : block_stmt.stmts){
            stmt->accept(*this);
        }
    } else {
        cur_func_->scope_mgr.enter_scope();
        for(auto& stmt : block_stmt.stmts){
            stmt->accept(*this);
        }
        cur_func_->scope_mgr.exit_scope();
    }
}

void Translator::visit(AST::ExpStmt& exp_stmt) {
    record_lineno(exp_stmt.line);
    exp_stmt.exp->accept(*this);
    push_opcode(Opcode::Pop);
}

void Translator::visit(AST::AssignStmt& assign_stmt) {
    record_lineno(assign_stmt.line); 
    auto push_val = [&](){
        if(assign_stmt.op == AST::AssignStmt::Op::Assign){
            assign_stmt.value->accept(*this);
        }else{
            assign_stmt.target->accept(*this);
            assign_stmt.value->accept(*this);
            switch (assign_stmt.op) {
                case AST::AssignStmt::Op::AddAssign: push_opcode(Opcode::Add); break;
                case AST::AssignStmt::Op::SubAssign: push_opcode(Opcode::Sub); break;
                case AST::AssignStmt::Op::MulAssign: push_opcode(Opcode::Mul); break;
                case AST::AssignStmt::Op::DivAssign: push_opcode(Opcode::Div); break;
                case AST::AssignStmt::Op::ModAssign: push_opcode(Opcode::Mod); break;
                case AST::AssignStmt::Op::BitAndAssign: push_opcode(Opcode::BitAnd); break;
                case AST::AssignStmt::Op::BitOrAssign: push_opcode(Opcode::BitOr); break;
                case AST::AssignStmt::Op::BitXorAssign: push_opcode(Opcode::BitXor); break;
                case AST::AssignStmt::Op::ShlAssign: push_opcode(Opcode::Shl); break;
                case AST::AssignStmt::Op::ShrAssign: push_opcode(Opcode::Shr); break;
                default: break;
            }
        }
    };
    
    if(assign_stmt.target->type == AST::Exp::ExpType::Identifier){
        push_val();
        auto* id_exp = static_cast<AST::IdentifierExp*>(assign_stmt.target.get());
        auto* var_sym = cur_func_->scope_mgr.resolve(id_exp->name);
        if(var_sym){
            if(!var_sym->is_mutable){
                REPORT_SEMANTIC_ERROR(assign_stmt.line, assign_stmt.column, "Cannot assign to immutable variable '{}'", id_exp->name);
            }
            push_opcode(Opcode::StoreVar);
            push_4b(var_sym->index);
        }else{
            push_opcode(Opcode::StoreGlobal);
            uint32_t pos = skip_4b();
            record_global_sym(id_exp->name, "", pos);
        }
    } else if(assign_stmt.target->type == AST::Exp::ExpType::MemberAccess){
        auto* member_access = static_cast<AST::MemberAccessExp*>(assign_stmt.target.get());
        std::string module_name;
        if(member_access->object->type == AST::Exp::ExpType::Identifier){
            auto* id_exp = static_cast<AST::IdentifierExp*>(member_access->object.get());
            auto it = alias_to_module_.find(id_exp->name);
            if(it != alias_to_module_.end()){
                module_name = it->second;
            }
        }
        if(!module_name.empty()){
            push_val();
            push_opcode(Opcode::StoreGlobal);
            uint32_t pos = skip_4b();
            record_global_sym(member_access->member, module_name, pos);
        } else {
            member_access->object->accept(*this);
            push_val();
            uint32_t member_idx = make_const_idx(CompileValue(member_access->member));
            push_opcode(Opcode::SetField);
            push_4b(member_idx);
        }
    } else if(assign_stmt.target->type == AST::Exp::ExpType::IndexAccess){
        auto* index_access = static_cast<AST::IndexAccessExp*>(assign_stmt.target.get());
        index_access->object->accept(*this);
        index_access->index->accept(*this);
        push_val();
        push_opcode(Opcode::IndexSet);
    } else {
        REPORT_SEMANTIC_ERROR(assign_stmt.line, assign_stmt.column, "Invalid assignment target");
    }
}

void Translator::visit(AST::VarDecStmt& var_dec_stmt) {
    record_lineno(var_dec_stmt.line);
    for(auto& var_dec : var_dec_stmt.var_decs){
        var_dec->accept(*this);
    }
}

void Translator::translate_branch(AST::Stmt& stmt) {
    if(stmt.type == AST::Stmt::StmtType::Block){
        stmt.accept(*this);
        return;
    }
    cur_func_->scope_mgr.enter_scope();
    stmt.accept(*this);
    cur_func_->scope_mgr.exit_scope();
}

void Translator::visit(AST::IfStmt& if_stmt) {
    record_lineno(if_stmt.line);
    if_stmt.cond->accept(*this);
    push_opcode(Opcode::JumpIfFalse);
    uint32_t next = skip_4b();
    translate_branch(*if_stmt.then_branch);
    if(if_stmt.else_branch){
        push_opcode(Opcode::Jump);
        uint32_t else_jump = skip_4b();
        set_4b(next, get_label());
        translate_branch(*if_stmt.else_branch);
        set_4b(else_jump, get_label());
    }else{
        set_4b(next, get_label());
    }
}

void Translator::visit(AST::WhileStmt& while_stmt) {
    record_lineno(while_stmt.line);
    cur_func_->break_pos_stack.push({});
    cur_func_->continue_pos_stack.push({});
    uint32_t loop_start = get_label();
    while_stmt.cond->accept(*this);
    push_opcode(Opcode::JumpIfFalse);
    uint32_t loop_end_pos = skip_4b();
    translate_branch(*while_stmt.body);
    push_opcode(Opcode::Jump);
    push_4b(loop_start);
    uint32_t loop_end = get_label();
    set_4b(loop_end_pos, loop_end);
    for(uint32_t break_pos : cur_func_->break_pos_stack.top()){
        set_4b(break_pos, loop_end);
    }
    for(uint32_t continue_pos : cur_func_->continue_pos_stack.top()){
        set_4b(continue_pos, loop_start);
    }
    cur_func_->break_pos_stack.pop();
    cur_func_->continue_pos_stack.pop();
}

void Translator::visit(AST::ForStmt& for_stmt) {
    record_lineno(for_stmt.line);
    cur_func_->break_pos_stack.push({});
    cur_func_->continue_pos_stack.push({});
    cur_func_->scope_mgr.enter_scope();
    uint32_t iter_slot = cur_func_->scope_mgr.declare("$iter", true);
    uint32_t val_slot = cur_func_->scope_mgr.declare(for_stmt.val_var_name, true);
    
    for_stmt.iterable->accept(*this);
    call_builtin(Builtin::GetIter);
    push_opcode(Opcode::StoreVar);
    push_4b(iter_slot);
    uint32_t loop_start = get_label();
    push_opcode(Opcode::LoadVar);
    push_4b(iter_slot);
    call_builtin(Builtin::IterNext);
    push_opcode(Opcode::Dup);
    push_opcode(Opcode::StoreVar);
    push_4b(val_slot);
    call_builtin(Builtin::Check);
    push_opcode(Opcode::JumpIfFalse);
    uint32_t loop_end_pos = skip_4b();
    translate_branch(*for_stmt.body);
    push_opcode(Opcode::Jump);
    push_4b(loop_start);
    uint32_t loop_end = get_label();
    set_4b(loop_end_pos, loop_end);
    for(uint32_t break_pos : cur_func_->break_pos_stack.top()){
        set_4b(break_pos, loop_end);
    }
    for(uint32_t continue_pos : cur_func_->continue_pos_stack.top()){
        set_4b(continue_pos, loop_start);
    }
    cur_func_->break_pos_stack.pop();
    cur_func_->continue_pos_stack.pop();

    cur_func_->scope_mgr.exit_scope();
}

void Translator::visit(AST::ReturnStmt& return_stmt) {
    record_lineno(return_stmt.line);
    if(return_stmt.value){
        return_stmt.value->accept(*this);
    } else {
        push_opcode(Opcode::LoadConst);
        push_4b(make_const_idx(CompileValue()));
    }
    push_opcode(Opcode::Ret);
}

void Translator::visit(AST::BreakStmt& break_stmt) {
    record_lineno(break_stmt.line);
    if(cur_func_->break_pos_stack.empty()){
        REPORT_SEMANTIC_ERROR(break_stmt.line, break_stmt.column, "Break statement not within a loop");
    }
    push_opcode(Opcode::Jump);
    uint32_t break_pos = skip_4b();
    cur_func_->break_pos_stack.top().push_back(break_pos);
}

void Translator::visit(AST::ContinueStmt& continue_stmt) {
    record_lineno(continue_stmt.line);
    if(cur_func_->continue_pos_stack.empty()){
        REPORT_SEMANTIC_ERROR(continue_stmt.line, continue_stmt.column, "Continue statement not within a loop");
    }
    push_opcode(Opcode::Jump);
    uint32_t continue_pos = skip_4b();
    cur_func_->continue_pos_stack.top().push_back(continue_pos);
}

void Translator::visit(AST::EmptyStmt& empty_stmt) {
    record_lineno(empty_stmt.line);
}

void Translator::visit(AST::ConditionalExp& conditional_exp) {
    record_lineno(conditional_exp.line);
    conditional_exp.cond->accept(*this);
    push_opcode(Opcode::JumpIfFalse);
    uint32_t else_pos = skip_4b();
    conditional_exp.then_branch->accept(*this);
    push_opcode(Opcode::Jump);
    uint32_t end_pos = skip_4b();
    set_4b(else_pos, get_label());
    conditional_exp.else_branch->accept(*this);
    set_4b(end_pos, get_label());
}

void Translator::visit(AST::BinaryExp& binary_exp) {
    record_lineno(binary_exp.line);
    if(binary_exp.op == AST::BinaryExp::Op::And){
        // NOTE: The result of the expression may not be a Bool, but that should not matter.
        binary_exp.left->accept(*this);
        push_opcode(Opcode::Dup);
        push_opcode(Opcode::JumpIfFalse);
        uint32_t end_pos = skip_4b();
        push_opcode(Opcode::Pop);
        binary_exp.right->accept(*this);
        set_4b(end_pos, get_label());
        return;
    } else if(binary_exp.op == AST::BinaryExp::Op::Or){
        binary_exp.left->accept(*this);
        push_opcode(Opcode::Dup);
        push_opcode(Opcode::JumpIfTrue);
        uint32_t end_pos = skip_4b();
        push_opcode(Opcode::Pop);
        binary_exp.right->accept(*this);
        set_4b(end_pos, get_label());
        return;
    }else{
        binary_exp.left->accept(*this);
        binary_exp.right->accept(*this);
        switch (binary_exp.op) {
            case AST::BinaryExp::Op::Add: push_opcode(Opcode::Add); break;
            case AST::BinaryExp::Op::Sub: push_opcode(Opcode::Sub); break;
            case AST::BinaryExp::Op::Mul: push_opcode(Opcode::Mul); break;
            case AST::BinaryExp::Op::Div: push_opcode(Opcode::Div); break;
            case AST::BinaryExp::Op::Mod: push_opcode(Opcode::Mod); break;
            case AST::BinaryExp::Op::Eq: push_opcode(Opcode::Eq); break;
            case AST::BinaryExp::Op::Neq: push_opcode(Opcode::Neq); break;
            case AST::BinaryExp::Op::Lt: push_opcode(Opcode::Lt); break;
            case AST::BinaryExp::Op::Gt: push_opcode(Opcode::Gt); break;
            case AST::BinaryExp::Op::Leq: push_opcode(Opcode::Le); break;
            case AST::BinaryExp::Op::Geq: push_opcode(Opcode::Ge); break;
            case AST::BinaryExp::Op::Is: push_opcode(Opcode::Is); break;
            case AST::BinaryExp::Op::BitAnd: push_opcode(Opcode::BitAnd); break;
            case AST::BinaryExp::Op::BitOr: push_opcode(Opcode::BitOr); break;
            case AST::BinaryExp::Op::BitXor: push_opcode(Opcode::BitXor); break;
            case AST::BinaryExp::Op::Shl: push_opcode(Opcode::Shl); break;
            case AST::BinaryExp::Op ::Shr: push_opcode(Opcode::Shr); break;
            default: assert(false); break;
        }
    }
}

void Translator::visit(AST::UnaryExp& unary_exp) {
    record_lineno(unary_exp.line);
    unary_exp.operand->accept(*this);
    switch (unary_exp.op) {
        case AST::UnaryExp::Op::Neg: push_opcode(Opcode::Neg); break;
        case AST::UnaryExp::Op::Not: push_opcode(Opcode::Not); break;
        case AST::UnaryExp::Op::BitNot: push_opcode(Opcode::BitNot); break;
        default: break;
    }
}

void Translator::visit(AST::CallExp& call_exp) {
    record_lineno(call_exp.line);
    // normal function call
    for(auto& arg : call_exp.args){
        arg->accept(*this);
    }
    if(call_exp.callee->type == AST::Exp::ExpType::Identifier){
        auto* id_exp = static_cast<AST::IdentifierExp*>(call_exp.callee.get());
        if(const BuiltinDesc* builtin = find_builtin(id_exp->name)){
            // built-in function call
            push_opcode(Opcode::CallBuiltin);
            push_1b(static_cast<uint8_t>(builtin->id));
            return;
        }
    }
    call_exp.callee->accept(*this);
    push_opcode(Opcode::Call);
    push_1b(static_cast<uint8_t>(call_exp.args.size()));
}

void Translator::visit(AST::MethodCallExp& method_call_exp) {
    record_lineno(method_call_exp.line);
    std::string module_name;
    if(method_call_exp.caller->type == AST::Exp::ExpType::Identifier){
        auto* id_exp = static_cast<AST::IdentifierExp*>(method_call_exp.caller.get());
        auto it = alias_to_module_.find(id_exp->name);
        if(it != alias_to_module_.end()){
            module_name = it->second;
        }
    }
    if(!module_name.empty()){
        for(auto& arg : method_call_exp.args){
            arg->accept(*this);
        }
        push_opcode(Opcode::LoadGlobal);
        uint32_t pos = skip_4b();
        push_opcode(Opcode::Call);
        push_1b(static_cast<uint8_t>(method_call_exp.args.size()));
        record_global_sym(method_call_exp.func_name, module_name, pos);
    }else{
        // method call
        for(auto& arg : method_call_exp.args){
            arg->accept(*this);
        }
        method_call_exp.caller->accept(*this);
        uint32_t func_idx = make_const_idx(CompileValue(method_call_exp.func_name));
        push_opcode(Opcode::CallMethod);
        push_1b(static_cast<uint8_t>(method_call_exp.args.size()));
        push_4b(func_idx);
    }
}

void Translator::visit(AST::SuperCallExp& super_call_exp) {
    record_lineno(super_call_exp.line);
    if(!cur_func_->in_method){
        REPORT_SEMANTIC_ERROR(super_call_exp.line, super_call_exp.column, "super() can only be used in methods");
    }
    for(auto& arg : super_call_exp.args){
        arg->accept(*this);
    }
    push_opcode(Opcode::LoadVar);
    push_4b(0); // "this" is always at slot 0
    uint32_t func_idx = make_const_idx(CompileValue(super_call_exp.method_name));
    push_opcode(Opcode::SuperCall);
    push_1b(static_cast<uint8_t>(super_call_exp.args.size()));
    push_4b(func_idx);
}

void Translator::visit(AST::MemberAccessExp& member_access_exp) {
    record_lineno(member_access_exp.line);
    std::string module_name;
    if(member_access_exp.object->type == AST::Exp::ExpType::Identifier){
        auto* id_exp = static_cast<AST::IdentifierExp*>(member_access_exp.object.get());
        auto it = alias_to_module_.find(id_exp->name);
        if(it != alias_to_module_.end()){
            module_name = it->second;
        }
    }
    if(!module_name.empty()){
        push_opcode(Opcode::LoadGlobal);
        uint32_t pos = skip_4b();
        record_global_sym(member_access_exp.member, module_name, pos);
    } else {
        member_access_exp.object->accept(*this);
        uint32_t member_idx = make_const_idx(CompileValue(member_access_exp.member));
        push_opcode(Opcode::GetField);
        push_4b(member_idx);
    }
}

void Translator::visit(AST::IndexAccessExp& index_access_exp) {
    record_lineno(index_access_exp.line);
    index_access_exp.object->accept(*this);
    index_access_exp.index->accept(*this);
    push_opcode(Opcode::IndexGet);
}

void Translator::visit(AST::IdentifierExp& identifier_exp) {
    record_lineno(identifier_exp.line);
    auto* var_sym = cur_func_->scope_mgr.resolve(identifier_exp.name);
    if(var_sym){
        push_opcode(Opcode::LoadVar);
        push_4b(var_sym->index);
    }else{
        push_opcode(Opcode::LoadGlobal);
        uint32_t pos = skip_4b();
        record_global_sym(identifier_exp.name, "", pos);
    }
}

void Translator::visit(AST::ThisExp& this_exp) {
    record_lineno(this_exp.line);
    push_opcode(Opcode::LoadVar);
    push_4b(0); // "this" is always at slot 0
    if(!cur_func_->in_method){
        REPORT_SEMANTIC_ERROR(this_exp.line, this_exp.column, "'this' can only be used in methods");
    }
}

void Translator::visit(AST::ArrayExp& array_exp) {
    record_lineno(array_exp.line);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue((int64_t)array_exp.elements.size())));
    call_builtin(Builtin::NewArray);
    for(int i = 0; i < array_exp.elements.size(); ++i){
        push_opcode(Opcode::Dup);
        push_opcode(Opcode::LoadConst);
        push_4b(make_const_idx(CompileValue((int64_t)i)));
        array_exp.elements[i]->accept(*this);
        push_opcode(Opcode::IndexSet);
    }
}

void Translator::visit(AST::MapExp& map_exp) {
    record_lineno(map_exp.line);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue((int64_t)map_exp.entries.size())));
    call_builtin(Builtin::NewMap);
    for(auto& entry : map_exp.entries){
        push_opcode(Opcode::Dup);
        entry.first->accept(*this);
        entry.second->accept(*this);
        push_opcode(Opcode::IndexSet);
    }
}

void Translator::visit(AST::IntLitExp& int_lit_exp) {
    record_lineno(int_lit_exp.line);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue(int_lit_exp.get_value())));
}

void Translator::visit(AST::FloatLitExp& float_lit_exp) {
    record_lineno(float_lit_exp.line);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue(float_lit_exp.value)));
}

void Translator::visit(AST::StrLitExp& str_lit_exp) {
    record_lineno(str_lit_exp.line);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue(str_lit_exp.value)));
}

void Translator::visit(AST::BoolLitExp& bool_lit_exp) {
    record_lineno(bool_lit_exp.line);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue(bool_lit_exp.value)));
}

void Translator::visit(AST::NullLitExp& null_lit_exp) {
    record_lineno(null_lit_exp.line);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue()));
}

void Translator::visit(AST::ArrayLitExp& array_lit_exp) {
    record_lineno(array_lit_exp.line);
    std::vector<CompileValue>* arr = new std::vector<CompileValue>();
    for(auto& elem : array_lit_exp.elements){
        auto elem_val = get_value(elem.get());
        arr->emplace_back(std::move(*elem_val));
    }
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue(arr)));
}

void Translator::visit(AST::MapLitExp& map_lit_exp) {
    record_lineno(map_lit_exp.line);
    std::vector<std::pair<CompileValue, CompileValue>>* m = new std::vector<std::pair<CompileValue, CompileValue>>();
    for(auto& entry : map_lit_exp.entries){
        auto key = get_value(entry.first.get());
        auto val = get_value(entry.second.get());
        m->emplace_back(std::move(*key), std::move(*val));
    }
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue(m)));
}

void Translator::visit(AST::FuncLitExp& func_lit_exp) {
    record_lineno(func_lit_exp.line);
    uint32_t proto_idx = compile_function_proto(func_lit_exp.params, func_lit_exp.body.get(), false);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue(new CompileFunction{proto_idx})));
}

std::unique_ptr<CompileValue> Translator::get_value(const AST::LiteralExp* exp) {
    switch(exp->type) {
        case AST::LiteralExp::LiteralType::Int: return std::make_unique<CompileValue>(static_cast<const AST::IntLitExp*>(exp)->get_value());
        case AST::LiteralExp::LiteralType::Float: return std::make_unique<CompileValue>(static_cast<const AST::FloatLitExp*>(exp)->value);
        case AST::LiteralExp::LiteralType::Str: return std::make_unique<CompileValue>(static_cast<const AST::StrLitExp*>(exp)->value);
        case AST::LiteralExp::LiteralType::Bool: return std::make_unique<CompileValue>(static_cast<const AST::BoolLitExp*>(exp)->value);
        case AST::LiteralExp::LiteralType::Null: return std::make_unique<CompileValue>();
        case AST::LiteralExp::LiteralType::Array: {
            auto arr_exp = static_cast<const AST::ArrayLitExp*>(exp);
            std::vector<CompileValue>* arr = new std::vector<CompileValue>();
            for(auto& elem : arr_exp->elements){
                auto elem_val = get_value(elem.get());
                arr->emplace_back(std::move(*elem_val));
            }
            return std::make_unique<CompileValue>(arr);
        }
        case AST::LiteralExp::LiteralType::Map: {
            auto map_exp = static_cast<const AST::MapLitExp*>(exp);
            std::vector<std::pair<CompileValue, CompileValue>>* m = new std::vector<std::pair<CompileValue, CompileValue>>();
            for(auto& entry : map_exp->entries){
                auto key = get_value(entry.first.get());
                auto val = get_value(entry.second.get());
                m->emplace_back(std::move(*key), std::move(*val));
            }
            return std::make_unique<CompileValue>(m);
        }
        case AST::LiteralExp::LiteralType::Func: {
            auto func_exp = static_cast<const AST::FuncLitExp*>(exp);
            uint32_t proto_idx = compile_function_proto(func_exp->params, func_exp->body.get(), false);
            return std::make_unique<CompileValue>(new CompileFunction{proto_idx});
        }
        default: return nullptr;
    }
}

uint32_t Translator::compile_function_proto(const std::vector<std::string>& params, AST::BlockStmt* body, bool is_method) {
    std::unique_ptr<FuncState> saved_func = std::move(cur_func_);
    cur_func_ = std::make_unique<FuncState>();
    module_->protos.push_back(std::make_unique<Proto>());
    cur_func_->proto = module_->protos.back().get();
    cur_func_->proto->index = module_->protos.size() - 1;
    cur_func_->proto->arity = params.size() + (is_method ? 1 : 0);
    cur_func_->in_method = is_method;
    cur_func_->scope_mgr.reset();
    cur_func_->scope_mgr.enter_scope();
    if(is_method){
        cur_func_->scope_mgr.declare("this", false);
    }
    for(auto& param_name : params){
        if(cur_func_->scope_mgr.declare(param_name, true) == -1){
            REPORT_SEMANTIC_ERROR(body->line, body->column, "Duplicate parameter name '{}' in function literal", param_name);
        }
    }
    body->accept(*this);
    push_opcode(Opcode::LoadConst);
    push_4b(make_const_idx(CompileValue()));
    push_opcode(Opcode::Ret);
    cur_func_->scope_mgr.exit_scope();
    cur_func_->proto->local_count = cur_func_->scope_mgr.max_index() + 1;
    cur_func_->proto->max_stack_size = calc_max_stack_size(cur_func_->proto->bytecode);
    uint32_t proto_idx = cur_func_->proto->index;
    cur_func_ = std::move(saved_func);
    return proto_idx;
}

int Translator::calc_max_stack_size(const std::vector<uint8_t>& bytecode) {
    // {
    //     std::cout << "====================\n";
    //     print_bytecode(bytecode);
    //     std::cout << "====================\n";
    // }
    
    if (bytecode.empty()) return 0;

    std::unordered_map<uint32_t, int> stack_depths;
    std::vector<std::pair<uint32_t, int>> worklist;

    auto add_to_worklist = [&](uint32_t pc, int depth) {
        auto it = stack_depths.find(pc);
        if (it == stack_depths.end()) {
            stack_depths[pc] = depth;
            worklist.push_back({pc, depth});
        } else {
            assert(it->second == depth);
        }
    };

    worklist.push_back({0, 0});
    stack_depths[0] = 0;

    int max_stack = 0;

    while (!worklist.empty()) {
        auto [pc, depth] = worklist.back();
        worklist.pop_back();

        if (depth > max_stack) max_stack = depth;
        if (pc >= bytecode.size()) continue;

        Opcode op = static_cast<Opcode>(bytecode[pc]);
        int delta = 0;
        uint32_t size = 1;
        bool has_fallthrough = true;

        switch (op) {
            case Opcode::LoadConst:
            case Opcode::LoadGlobal:
            case Opcode::LoadVar:
                delta = 1;
                size = 5;
                break;
            case Opcode::StoreGlobal:
            case Opcode::StoreVar:
                delta = -1;
                size = 5;
                break;
            case Opcode::Add:
            case Opcode::Sub:
            case Opcode::Mul:
            case Opcode::Div:
            case Opcode::Mod:
            case Opcode::BitAnd:
            case Opcode::BitOr:
            case Opcode::BitXor:
            case Opcode::Shl:
            case Opcode::Shr:
            case Opcode::Eq:
            case Opcode::Neq:
            case Opcode::Lt:
            case Opcode::Gt:
            case Opcode::Le:
            case Opcode::Ge:
            case Opcode::Is:
                delta = -1;
                size = 1;
                break;
            case Opcode::Neg:
            case Opcode::Not:
            case Opcode::BitNot:
                delta = 0;
                size = 1;
                break;
            case Opcode::Jump: {
                delta = 0;
                size = 5;
                has_fallthrough = false;
                uint32_t target;
                std::memcpy(&target, &bytecode[pc + 1], 4);
                add_to_worklist(target, depth);
                break;
            }
            case Opcode::JumpIfFalse:
            case Opcode::JumpIfTrue: {
                delta = -1;
                size = 5;
                uint32_t target;
                std::memcpy(&target, &bytecode[pc + 1], 4);
                int new_depth = depth + delta;
                add_to_worklist(pc + size, new_depth);
                add_to_worklist(target, new_depth);
                has_fallthrough = false;
                break;
            }
            case Opcode::Ret:
                delta = -1;
                size = 1;
                has_fallthrough = false;
                assert(depth + delta == 0);
                break;
            case Opcode::Call: {
                uint8_t arg_count = bytecode[pc + 1];
                delta = -static_cast<int>(arg_count);
                size = 2;
                break;
            }
            case Opcode::GetField:
                delta = 0;
                size = 5;
                break;
            case Opcode::SetField:
                delta = -2;
                size = 5;
                break;
            case Opcode::CallMethod: {
                uint8_t arg_count = bytecode[pc + 1];
                delta = -static_cast<int>(arg_count);
                size = 6;
                break;
            }
            case Opcode::SuperCall: {
                uint8_t arg_count = bytecode[pc + 1];
                delta = -static_cast<int>(arg_count);
                size = 6;
                break;
            }
            case Opcode::IndexGet:
                delta = -1;
                size = 1;
                break;
            case Opcode::IndexSet:
                delta = -3;
                size = 1;
                break;
            case Opcode::Pop:
                delta = -1;
                size = 1;
                break;
            case Opcode::Dup:
                delta = 1;
                size = 1;
                break;
            case Opcode::CallBuiltin: {
                uint8_t id = bytecode[pc + 1];
                delta = kBuiltinTable[id].stack_delta;
                size = 2;
                break;
            }
            case Opcode::Nop:
                delta = 0;
                size = 1;
                break;
            case Opcode::Halt:
                delta = 0;
                size = 1;
                has_fallthrough = false;
                break;
            default:
                delta = 0;
                size = 1;
                break;
        }

        if (has_fallthrough) {
            int new_depth = depth + delta;
            add_to_worklist(pc + size, new_depth);
        }
    }

    return max_stack;
}

} // namespace Zeta
