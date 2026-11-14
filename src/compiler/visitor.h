#pragma once

namespace Zeta {
namespace AST {
    class Program;
    class Import;
    class Dec;
    class VarDec;
    class FuncDec;
    class ClassDec;
    class Stmt;
    class BlockStmt;
    class ExpStmt;
    class AssignStmt;
    class VarDecStmt;
    class IfStmt;
    class WhileStmt;
    class ForStmt;
    class ReturnStmt;
    class BreakStmt;
    class ContinueStmt;
    class EmptyStmt;
    class Exp;
    class ConditionalExp;
    class BinaryExp;
    class UnaryExp;
    class CallExp;
    class MethodCallExp;
    class SuperCallExp;
    class MemberAccessExp;
    class IndexAccessExp;
    class IdentifierExp;
    class ThisExp;
    class ArrayExp;
    class MapExp;
    class LiteralExp;
    class IntLitExp;
    class FloatLitExp;
    class StrLitExp;
    class BoolLitExp;
    class NullLitExp;
    class ArrayLitExp;
    class MapLitExp;
    class FuncLitExp;
}
class Visitor {
public:
    virtual void visit(AST::Program& program) = 0;
    virtual void visit(AST::Import& import) = 0;
    virtual void visit(AST::VarDec& var_dec) = 0;
    virtual void visit(AST::FuncDec& func_dec) = 0;
    virtual void visit(AST::ClassDec& class_dec) = 0;
    virtual void visit(AST::BlockStmt& block_stmt) = 0;
    virtual void visit(AST::ExpStmt& exp_stmt) = 0;
    virtual void visit(AST::AssignStmt& assign_stmt) = 0;
    virtual void visit(AST::VarDecStmt& var_dec_stmt) = 0;
    virtual void visit(AST::IfStmt& if_stmt) = 0;
    virtual void visit(AST::WhileStmt& while_stmt) = 0;
    virtual void visit(AST::ForStmt& for_stmt) = 0;
    virtual void visit(AST::ReturnStmt& return_stmt) = 0;
    virtual void visit(AST::BreakStmt& break_stmt) = 0;
    virtual void visit(AST::ContinueStmt& continue_stmt) = 0;
    virtual void visit(AST::EmptyStmt& empty_stmt) = 0;
    virtual void visit(AST::ConditionalExp& conditional_exp) = 0;
    virtual void visit(AST::BinaryExp& binary_exp) = 0;
    virtual void visit(AST::UnaryExp& unary_exp) = 0;
    virtual void visit(AST::CallExp& call_exp) = 0;
    virtual void visit(AST::MethodCallExp& method_call_exp) = 0;
    virtual void visit(AST::SuperCallExp& super_call_exp) = 0;
    virtual void visit(AST::MemberAccessExp& member_access_exp) = 0;
    virtual void visit(AST::IndexAccessExp& index_access_exp) = 0;
    virtual void visit(AST::IdentifierExp& identifier_exp) = 0;
    virtual void visit(AST::ThisExp& this_exp) = 0;
    virtual void visit(AST::ArrayExp& array_exp) = 0;
    virtual void visit(AST::MapExp& map_exp) = 0;
    virtual void visit(AST::IntLitExp& int_lit_exp) = 0;
    virtual void visit(AST::FloatLitExp& float_lit_exp) = 0;
    virtual void visit(AST::StrLitExp& str_lit_exp) = 0;
    virtual void visit(AST::BoolLitExp& bool_lit_exp) = 0;
    virtual void visit(AST::NullLitExp& null_lit_exp) = 0;
    virtual void visit(AST::ArrayLitExp& array_lit_exp) = 0;
    virtual void visit(AST::MapLitExp& map_lit_exp) = 0;
    virtual void visit(AST::FuncLitExp& func_lit_exp) = 0;
};

} // namespace Zeta
