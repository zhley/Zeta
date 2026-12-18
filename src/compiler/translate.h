#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stack>
#include <unordered_map>
#include <vector>
#include <algorithm>

#include "bytecode.h"
#include "visitor.h"

namespace Zeta {

// TODO: 加入闭包上值支持
// Local scope management.
class ScopeManager {
public:
    struct Scope{
        struct Sym{
            uint32_t index;
            bool is_mutable;
        };
        std::unordered_map<std::string, Sym> symbols;
    };
    void enter_scope();
    void exit_scope();
    uint32_t declare(const std::string& name, bool is_mutable);
    const Scope::Sym* resolve(const std::string& name) const;
    void reset();
    
    bool empty(){ return scopes_.empty(); }
    uint32_t max_index() const { return max_index_; }

private:
    std::vector<std::unique_ptr<Scope>> scopes_;
    std::vector<uint32_t> saved_next_indices_; 
    uint32_t next_index_ = 0;
    uint32_t max_index_ = 0;
};

class Translator : public Visitor {
public:
    std::unique_ptr<Module> translate(AST::Program* program);

    void visit(AST::Program& program) override;
    void visit(AST::Import& import) override;
    void visit(AST::VarDec& var_dec) override;
    void visit(AST::FuncDec& func_dec) override;
    void visit(AST::ClassDec& class_dec) override;
    void visit(AST::BlockStmt& block_stmt) override;
    void visit(AST::ExpStmt& exp_stmt) override;
    void visit(AST::AssignStmt& assign_stmt) override;
    void visit(AST::VarDecStmt& var_dec_stmt) override;
    void visit(AST::IfStmt& if_stmt) override;
    void visit(AST::WhileStmt& while_stmt) override;
    void visit(AST::ForStmt& for_stmt) override;
    void visit(AST::ReturnStmt& return_stmt) override;
    void visit(AST::BreakStmt& break_stmt) override;
    void visit(AST::ContinueStmt& continue_stmt) override;
    void visit(AST::EmptyStmt& empty_stmt) override;
    void visit(AST::ConditionalExp& conditional_exp) override;
    void visit(AST::BinaryExp& binary_exp) override;
    void visit(AST::UnaryExp& unary_exp) override;
    void visit(AST::CallExp& call_exp) override;
    void visit(AST::MethodCallExp& method_call_exp) override;
    void visit(AST::SuperCallExp& super_call_exp) override;
    void visit(AST::MemberAccessExp& member_access_exp) override;
    void visit(AST::IndexAccessExp& index_access_exp) override;
    void visit(AST::IdentifierExp& identifier_exp) override;
    void visit(AST::ThisExp& this_exp) override;
    void visit(AST::ArrayExp& array_exp) override;
    void visit(AST::MapExp& map_exp) override;
    void visit(AST::IntLitExp& int_lit_exp) override;
    void visit(AST::FloatLitExp& float_lit_exp) override;
    void visit(AST::StrLitExp& str_lit_exp) override;
    void visit(AST::BoolLitExp& bool_lit_exp) override;
    void visit(AST::NullLitExp& null_lit_exp) override;
    void visit(AST::ArrayLitExp& array_lit_exp) override;
    void visit(AST::MapLitExp& map_lit_exp) override;
    void visit(AST::FuncLitExp& func_lit_exp) override;

private:
    // State
    Module* module_ = nullptr;
    std::unordered_map<std::string, std::string> alias_to_module_; 
    
    uint32_t lineno_ = 1;
    struct FuncState {
        Proto* proto = nullptr;
        bool in_method = false;
        ScopeManager scope_mgr;

        std::stack<std::vector<uint32_t>> break_pos_stack;
        std::stack<std::vector<uint32_t>> continue_pos_stack;
    };
    std::unique_ptr<FuncState> cur_func_;

    uint32_t push_opcode(Opcode opcode) {
        uint32_t offset = cur_func_->proto->bytecode.size();
        cur_func_->proto->bytecode.push_back(static_cast<uint8_t>(opcode));
        return offset;
    }

    uint32_t push_1b(uint8_t value) {
        uint32_t offset = cur_func_->proto->bytecode.size();
        cur_func_->proto->bytecode.push_back(value);
        return offset;
    }

    uint32_t push_4b(uint32_t value){
        cur_func_->proto->bytecode.resize(cur_func_->proto->bytecode.size() + 4);
        uint32_t offset = cur_func_->proto->bytecode.size() - 4;
        std::memcpy(cur_func_->proto->bytecode.data() + offset, &value, 4);
        return offset;
    }

    uint32_t set_4b(uint32_t offset, uint32_t value){
        std::memcpy(cur_func_->proto->bytecode.data() + offset, &value, 4);
        return offset;
    }

    uint32_t skip_4b(){
        cur_func_->proto->bytecode.resize(cur_func_->proto->bytecode.size() + 4);
        return cur_func_->proto->bytecode.size() - 4;
    }

    uint32_t get_label() {
        return cur_func_->proto->bytecode.size();
    }

    void call_builtin(Builtin builtin) {
        push_opcode(Opcode::CallBuiltin);
        cur_func_->proto->bytecode.push_back(static_cast<uint8_t>(builtin));
    }

    // const
    uint32_t make_const_idx(CompileValue val) {
        for(size_t i = 0; i < cur_func_->proto->constants.size(); ++i){
            if(cur_func_->proto->constants[i] == val){
                return i;
            }
        }
        cur_func_->proto->constants.emplace_back(std::move(val));
        return cur_func_->proto->constants.size() - 1;
    }

    void record_global_sym(const std::string& name, const std::string& module_name, uint32_t pos) {
        if(module_name.empty()){
            auto it = module_->global_syms.find(name);
            if(it == module_->global_syms.end()){
                auto it = std::find(module_->external_syms.begin(), module_->external_syms.end(), ExtSymbol{name, ""});
                if(it == module_->external_syms.end()){
                    module_->external_syms.push_back({name, ""});
                    it = module_->external_syms.end() - 1;
                }
                it->relocations.push_back({cur_func_->proto->index, pos});
            } else {
                it->second.relocations.push_back({cur_func_->proto->index, pos});
            }
        } else {
            auto it = std::find(module_->external_syms.begin(), module_->external_syms.end(), ExtSymbol{name, module_name});
            if(it == module_->external_syms.end()){
                module_->external_syms.push_back({name, module_name});
                it = module_->external_syms.end() - 1;
            }
            it->relocations.push_back({cur_func_->proto->index, pos});
        }
    }

    const BuiltinDesc* find_builtin(const std::string& name) {
        for(int i = 0; i < kBuiltinTableSize; ++i){
            if(kBuiltinTable[i].func_name == name){
                return &kBuiltinTable[i];
            }
        }
        return nullptr;
    }

    void record_lineno(uint32_t node_lineno){
        assert(cur_func_);
        if(lineno_ != node_lineno) {
            cur_func_->proto->line_info.push_back({static_cast<uint32_t>(cur_func_->proto->bytecode.size()), node_lineno});
            lineno_ = node_lineno;
        }
    }

    std::unique_ptr<CompileValue> get_value(const AST::LiteralExp* exp);
    void translate_branch(AST::Stmt& stmt);
    uint32_t compile_function_proto(const std::vector<std::string>& params, AST::BlockStmt* body, bool is_method = false);
    int calc_max_stack_size(const std::vector<uint8_t>& bytecode);
};

} // namespace Zeta
