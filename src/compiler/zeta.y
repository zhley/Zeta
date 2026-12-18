%code requires {
    #include "compiler/ast.h"
    #include "compiler/error.h"

    #include <memory>
    #include <string>
    #include <utility>
    #include <vector>
    #include <assert.h>
    #include <cstdint>
    #include <limits>

    enum Relop { RP_EQ, RP_NEQ, RP_LT, RP_GT, RP_LEQ, RP_GEQ, RP_IS };
    enum AssignOp { AS_ASSIGN, AS_PLUS, AS_MINUS, AS_STAR, AS_DIV, AS_MOD, AS_BITAND, AS_BITOR, AS_BITXOR, AS_LSHIFT, AS_RSHIFT };

    extern int yylineno;
    extern int yycolumn;

    Zeta::AST::AssignStmt::Op to_assign_op(AssignOp assign_op);
    Zeta::AST::BinaryExp::Op relop_to_binary_op(Relop relop);
    void yyerror(const char* msg);
    std::unique_ptr<Zeta::AST::IntLitExp> make_int_lit(uint64_t magnitude, int line, int column);
    std::unique_ptr<Zeta::AST::Exp> try_exp_fold(std::unique_ptr<Zeta::AST::Exp> exp);

    namespace Zeta::ParserTypes {
        using ImportList = std::vector<std::unique_ptr<Zeta::AST::Import>>;
        using DecList = std::vector<std::unique_ptr<Zeta::AST::Dec>>;
        using VarDecList = std::vector<std::unique_ptr<Zeta::AST::VarDec>>;
        using StmtList = std::vector<std::unique_ptr<Zeta::AST::Stmt>>;
        using ExpList = std::vector<std::unique_ptr<Zeta::AST::Exp>>;
        using MapEntryList = std::vector<std::pair<std::unique_ptr<Zeta::AST::Exp>, std::unique_ptr<Zeta::AST::Exp>>>;
        using ParamList = std::vector<std::string>;
    }

    #define SET_POS(node, loc) \
        do { \
            (node)->line = (loc).begin.line; \
            (node)->column = (loc).begin.column; \
        } while(0)
}

%code top{
    #include "compiler/ast.h"
    using namespace Zeta::AST;
}

%code {
    Zeta::Parser::symbol_type yylex();
}

%language "c++"
%locations
%define api.namespace {Zeta}
%define api.parser.class {Parser}
%define api.value.type variant
%define api.token.constructor
%define parse.error verbose
%parse-param { std::unique_ptr<Zeta::AST::Program>& root }
%token END 0
%token <uint64_t> INT
%token <double> FLOAT
%token <bool> BOOL
%token <Relop> RELOP
%token <AssignOp> ASSIGN
%token <std::string> ID STR
%token NULL_
%token VAR LET FN RETURN IF ELSE WHILE FOR BREAK CONTINUE CLASS EXTENDS THIS IMPORT AS SUPER
%token AND OR LSHIFT RSHIFT SEMI DOT COMMA COLON QMARK LP RP LB RB LC RC PLUS MINUS STAR DIV MOD NOT BITAND BITOR BITXOR BITNOT

%right ASSIGN 
%right QMARK COLON
%left OR
%left AND
%left RELOP
%left BITOR
%left BITXOR
%left BITAND
%left LSHIFT RSHIFT
%left PLUS MINUS
%left STAR DIV MOD
%right NOT BITNOT MINUS_S
%left LP RP LB RB DOT
%right ELSE

%type <std::unique_ptr<Zeta::AST::Program>> Program
%type <Zeta::ParserTypes::ImportList> ImportList
%type <std::unique_ptr<Zeta::AST::Import>> Import
%type <Zeta::ParserTypes::DecList> DecList
%type <Zeta::ParserTypes::VarDecList> VarDec VarList
%type <std::unique_ptr<Zeta::AST::VarDec>> Var
%type <std::unique_ptr<Zeta::AST::FuncDec>> FuncDec
%type <Zeta::ParserTypes::ParamList> ParamList
%type <std::string> Param
%type <std::unique_ptr<Zeta::AST::ClassDec>> ClassDec
%type <Zeta::ParserTypes::DecList> ClassBody
%type <Zeta::ParserTypes::StmtList> StmtList
%type <std::unique_ptr<Zeta::AST::Stmt>> Stmt
%type <std::unique_ptr<Zeta::AST::BlockStmt>> BlockStmt
%type <std::unique_ptr<Zeta::AST::Exp>> Exp Literal ArrayLit MapLit FuncLit
%type <Zeta::ParserTypes::ExpList> ArgList ElemList
%type <Zeta::ParserTypes::MapEntryList> MapElemList
%type <std::pair<std::unique_ptr<Zeta::AST::Exp>, std::unique_ptr<Zeta::AST::Exp>>> MapElem

%%
Program: ImportList DecList { auto p = std::make_unique<Program>(); SET_POS(p, @$); p->imports = std::move($1); p->decs = std::move($2); $$ = std::move(p); root = std::move($$); }
    ;

ImportList: ImportList Import { $1.push_back(std::move($2)); $$ = std::move($1); }
    | { $$ = Zeta::ParserTypes::ImportList{}; }
    ;
Import: IMPORT STR SEMI { auto t = std::make_unique<Import>(); SET_POS(t, @$); t->path = std::move($2); $$ = std::move(t); }
    | IMPORT STR AS ID SEMI { auto t = std::make_unique<Import>(); SET_POS(t, @$); t->path = std::move($2); t->alias = std::move($4); $$ = std::move(t); }
    ;

DecList: DecList VarDec SEMI { for(auto& d: $2) $1.push_back(std::unique_ptr<Dec>(std::move(d))); $$ = std::move($1); }
    | DecList FuncDec { $1.push_back(std::unique_ptr<Dec>(std::move($2))); $$ = std::move($1); }
    | DecList ClassDec { $1.push_back(std::unique_ptr<Dec>(std::move($2))); $$ = std::move($1); }
    | { $$ = Zeta::ParserTypes::DecList{}; }
    ;

VarDec: LET VarList { for(auto& v: $2) v->is_mutable = false; $$ = std::move($2); }
    | VAR VarList { $$ = std::move($2); }
    ;
VarList: VarList COMMA Var { $1.push_back(std::move($3)); $$ = std::move($1); }
    | Var { Zeta::ParserTypes::VarDecList t; t.push_back(std::move($1)); $$ = std::move(t); }
    ;
Var: ID { auto t = std::make_unique<VarDec>(); SET_POS(t, @$); t->name = std::move($1); t->is_mutable = true; $$ = std::move(t); }
    | ID ASSIGN Exp { auto t = std::make_unique<VarDec>(); SET_POS(t, @$); t->name = std::move($1); t->is_mutable = true; t->init = std::move($3); $$ = std::move(t); if($2 != AS_ASSIGN) { Zeta::Parser::error(@2, "Initialization only allowed with '='"); } }
    ;

FuncDec: FN ID LP ParamList RP BlockStmt { auto f = std::make_unique<FuncDec>(); SET_POS(f, @$); f->name = std::move($2); f->params = std::move($4); $6->is_func_body = true; f->body = std::move($6); $$ = std::move(f); }
    | FN ID LP RP BlockStmt { auto f = std::make_unique<FuncDec>(); SET_POS(f, @$); f->name = std::move($2); $5->is_func_body = true; f->body = std::move($5); $$ = std::move(f); }
    ;
ParamList: ParamList COMMA Param { $1.push_back(std::move($3)); $$ = std::move($1); }
    | Param { Zeta::ParserTypes::ParamList t; t.push_back(std::move($1)); $$ = std::move(t); }
    ;
Param: ID { $$ = std::move($1); }
    ;

ClassDec: CLASS ID LC ClassBody RC { auto c = std::make_unique<ClassDec>(); SET_POS(c, @$); c->name = std::move($2); c->members = std::move($4); $$ = std::move(c); }
    | CLASS ID EXTENDS ID LC ClassBody RC { auto c = std::make_unique<ClassDec>(); SET_POS(c, @$); c->name = std::move($2); c->base = std::make_pair(std::string(), std::move($4)); c->members = std::move($6); $$ = std::move(c); }
    | CLASS ID EXTENDS ID DOT ID LC ClassBody RC { auto c = std::make_unique<ClassDec>(); SET_POS(c, @$); c->name = std::move($2); c->base = std::make_pair(std::move($4), std::move($6)); c->members = std::move($8); $$ = std::move(c); }
    ;
ClassBody: ClassBody VarDec SEMI { for(auto& d: $2) $1.push_back(std::unique_ptr<Dec>(std::move(d))); $$ = std::move($1); }
    | ClassBody FuncDec { $1.push_back(std::unique_ptr<Dec>(std::move($2))); $$ = std::move($1); }
    | { $$ = Zeta::ParserTypes::DecList{}; }
    ;

StmtList: StmtList Stmt { $1.push_back(std::move($2)); $$ = std::move($1); }
    | Stmt { Zeta::ParserTypes::StmtList t; t.push_back(std::move($1)); $$ = std::move(t); }
    ;
BlockStmt: LC StmtList RC { auto b = std::make_unique<BlockStmt>(); SET_POS(b, @$); b->stmts = std::move($2); $$ = std::move(b); }
    | LC RC { auto b = std::make_unique<BlockStmt>(); SET_POS(b, @$); $$ = std::move(b); }
    ;
Stmt: VarDec SEMI { auto s = std::make_unique<VarDecStmt>(); SET_POS(s, @$); s->var_decs = std::move($1); $$ = std::move(s); }
    | BlockStmt { $$ = std::move($1); }
    | Exp ASSIGN Exp SEMI { auto s = std::make_unique<AssignStmt>(); SET_POS(s, @$); s->op = to_assign_op($2); s->target = std::move($1); s->value = std::move($3); $$ = std::move(s); }
    | Exp SEMI { auto s = std::make_unique<ExpStmt>(); SET_POS(s, @$); s->exp = std::move($1); $$ = std::move(s); }
    | IF LP Exp RP Stmt %prec ELSE { auto s = std::make_unique<IfStmt>(); SET_POS(s, @$); s->cond = std::move($3); s->then_branch = std::move($5); $$ = std::move(s); }
    | IF LP Exp RP Stmt ELSE Stmt { auto s = std::make_unique<IfStmt>(); SET_POS(s, @$); s->cond = std::move($3); s->then_branch = std::move($5); s->else_branch = std::move($7); $$ = std::move(s); }
    | WHILE LP Exp RP Stmt { auto s = std::make_unique<WhileStmt>(); SET_POS(s, @$); s->cond = std::move($3); s->body = std::move($5); $$ = std::move(s); }
    | FOR LP ID COLON Exp RP Stmt { auto s = std::make_unique<ForStmt>(); SET_POS(s, @$); s->val_var_name = std::move($3); s->iterable = std::move($5); s->body = std::move($7); $$ = std::move(s); }
    | BREAK SEMI { auto s = std::make_unique<BreakStmt>(); SET_POS(s, @$); $$ = std::move(s); }
    | CONTINUE SEMI { auto s = std::make_unique<ContinueStmt>(); SET_POS(s, @$); $$ = std::move(s); }
    | RETURN SEMI { auto s = std::make_unique<ReturnStmt>(); SET_POS(s, @$); $$ = std::move(s); }
    | RETURN Exp SEMI { auto s = std::make_unique<ReturnStmt>(); SET_POS(s, @$); s->value = std::move($2); $$ = std::move(s); }
    | SEMI { auto s = std::make_unique<EmptyStmt>(); SET_POS(s, @$); $$ = std::move(s); }
    ;

Exp: Exp QMARK Exp COLON Exp { auto e = std::make_unique<ConditionalExp>(); SET_POS(e, @$); e->cond = std::move($1); e->then_branch = std::move($3); e->else_branch = std::move($5); $$ = try_exp_fold(std::move(e)); }
    | Exp RELOP Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = relop_to_binary_op($2); e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp AND Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::And; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp OR Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::Or; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp LSHIFT Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::Shl; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp RSHIFT Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::Shr; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp PLUS Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::Add; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp MINUS Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::Sub; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp STAR Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::Mul; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp DIV Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::Div; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp MOD Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::Mod; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp BITAND Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::BitAnd; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp BITOR Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::BitOr; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | Exp BITXOR Exp { auto e = std::make_unique<BinaryExp>(); SET_POS(e, @$); e->op = BinaryExp::Op::BitXor; e->left = std::move($1); e->right = std::move($3); $$ = try_exp_fold(std::move(e)); }
    | MINUS Exp %prec MINUS_S { auto e = std::make_unique<UnaryExp>(); SET_POS(e, @$); e->op = UnaryExp::Op::Neg; e->operand = std::move($2); $$ = try_exp_fold(std::move(e)); }
    | NOT Exp { auto e = std::make_unique<UnaryExp>(); SET_POS(e, @$); e->op = UnaryExp::Op::Not; e->operand = std::move($2); $$ = try_exp_fold(std::move(e)); }
    | BITNOT Exp { auto e = std::make_unique<UnaryExp>(); SET_POS(e, @$); e->op = UnaryExp::Op::BitNot; e->operand = std::move($2); $$ = try_exp_fold(std::move(e)); }
    | LP Exp RP { $$ = std::move($2); }
    | Exp DOT ID LP ArgList RP { auto e = std::make_unique<MethodCallExp>(); SET_POS(e, @$); e->caller = std::move($1); e->func_name = std::move($3); e->args = std::move($5); $$ = std::move(e); }
    | Exp DOT ID LP RP { auto e = std::make_unique<MethodCallExp>(); SET_POS(e, @$); e->caller = std::move($1); e->func_name = std::move($3); $$ = std::move(e); }
    | Exp LP ArgList RP { auto e = std::make_unique<CallExp>(); SET_POS(e, @$); e->callee = std::move($1); e->args = std::move($3); $$ = std::move(e); }
    | Exp LP RP { auto e = std::make_unique<CallExp>(); SET_POS(e, @$); e->callee = std::move($1); $$ = std::move(e); }
    | Exp DOT ID { auto e = std::make_unique<MemberAccessExp>(); SET_POS(e, @$); e->object = std::move($1); e->member = std::move($3); $$ = std::move(e); }
    | Exp LB Exp RB { auto e = std::make_unique<IndexAccessExp>(); SET_POS(e, @$); e->object = std::move($1); e->index = std::move($3); $$ = std::move(e); }
    | SUPER DOT ID LP ArgList RP { auto e = std::make_unique<SuperCallExp>(); SET_POS(e, @$); e->method_name = std::move($3); e->args = std::move($5); $$ = std::move(e); }
    | SUPER DOT ID LP RP { auto e = std::make_unique<SuperCallExp>(); SET_POS(e, @$); e->method_name = std::move($3); $$ = std::move(e); }
    | ID { auto e = std::make_unique<IdentifierExp>(); SET_POS(e, @$); e->name = std::move($1); $$ = std::move(e); }
    | Literal { $$ = std::move($1); }
    | THIS { auto e = std::make_unique<ThisExp>(); SET_POS(e, @$); $$ = std::move(e); }
    ;
ArgList: ArgList COMMA Exp { $1.push_back(std::move($3)); $$ = std::move($1); }
    | Exp { Zeta::ParserTypes::ExpList t; t.push_back(std::move($1)); $$ = std::move(t); }
    ;
Literal: INT { $$ = make_int_lit($1, @$.begin.line, @$.begin.column); }
    | FLOAT { auto e = std::make_unique<FloatLitExp>(); SET_POS(e, @$); e->value = $1; $$ = std::move(e); }
    | BOOL { auto e = std::make_unique<BoolLitExp>(); SET_POS(e, @$); e->value = $1; $$ = std::move(e); }
    | NULL_ { auto e = std::make_unique<NullLitExp>(); SET_POS(e, @$); $$ = std::move(e); }
    | STR { auto e = std::make_unique<StrLitExp>(); SET_POS(e, @$); e->value = std::move($1); $$ = std::move(e); }
    | ArrayLit { $1 = try_exp_fold(std::move($1)); $$ = std::move($1); }
    | MapLit { $1 = try_exp_fold(std::move($1)); $$ = std::move($1); }
    | FuncLit { $1 = try_exp_fold(std::move($1)); $$ = std::move($1); }
    ;
ArrayLit: LB RB { auto e = std::make_unique<ArrayExp>(); SET_POS(e, @$); $$ = std::move(e); }
    | LB Exp RB { auto e = std::make_unique<ArrayExp>(); SET_POS(e, @$); e->elements.push_back(std::move($2)); $$ = std::move(e); }
    | LB Exp COMMA ElemList RB { auto e = std::make_unique<ArrayExp>(); SET_POS(e, @$); e->elements.push_back(std::move($2)); e->elements.insert(e->elements.end(), std::make_move_iterator($4.begin()), std::make_move_iterator($4.end())); $$ = std::move(e); }
    ;
ElemList: ElemList COMMA Exp { $1.push_back(std::move($3)); $$ = std::move($1); }
    | Exp { Zeta::ParserTypes::ExpList t; t.push_back(std::move($1)); $$ = std::move(t); }
    ;
MapLit: LC MapElemList RC { auto e = std::make_unique<MapExp>(); SET_POS(e, @$); e->entries = std::move($2); $$ = std::move(e); }
    | LC COLON RC { auto e = std::make_unique<MapExp>(); SET_POS(e, @$); $$ = std::move(e); }
    ;
MapElemList: MapElemList COMMA MapElem { $1.push_back(std::move($3)); $$ = std::move($1); }
    | MapElem { Zeta::ParserTypes::MapEntryList t; t.push_back(std::move($1)); $$ = std::move(t); }
    ;
MapElem: ID COLON Exp { auto key = std::make_unique<StrLitExp>(); SET_POS(key, @1); key->value = std::move($1); $$ = std::make_pair(std::move(key), std::move($3)); }
    | INT COLON Exp { auto key = make_int_lit($1, @1.begin.line, @1.begin.column); $$ = std::make_pair(std::move(key), std::move($3)); }
    | FLOAT COLON Exp { auto key = std::make_unique<FloatLitExp>(); SET_POS(key, @1); key->value = $1; $$ = std::make_pair(std::move(key), std::move($3)); }
    | STR COLON Exp { auto key = std::make_unique<StrLitExp>(); SET_POS(key, @1); key->value = std::move($1); $$ = std::make_pair(std::move(key), std::move($3)); }
    | BOOL COLON Exp { auto key = std::make_unique<BoolLitExp>(); SET_POS(key, @1); key->value = $1; $$ = std::make_pair(std::move(key), std::move($3)); }
    | NULL_ COLON Exp { auto key = std::make_unique<NullLitExp>(); SET_POS(key, @1); $$ = std::make_pair(std::move(key), std::move($3)); }
    | LB Exp RB COLON Exp { $$ = std::make_pair(std::move($2), std::move($5)); }
    ;
FuncLit: FN LP ParamList RP BlockStmt { auto f = std::make_unique<FuncLitExp>(); SET_POS(f, @$); f->params = std::move($3); $5->is_func_body = true; f->body = std::move($5); $$ = std::move(f); }
    | FN LP RP BlockStmt { auto f = std::make_unique<FuncLitExp>(); SET_POS(f, @$); $4->is_func_body = true; f->body = std::move($4); $$ = std::move(f); }
    ;

%%

void Zeta::Parser::error(const location_type& loc, const std::string& msg) {
    REPORT_SYNTAX_ERROR(loc.begin.line, loc.begin.column, "{}", msg);
}

Zeta::AST::AssignStmt::Op to_assign_op(AssignOp assign_op) {
    switch(assign_op) {
        case AS_ASSIGN: return Zeta::AST::AssignStmt::Op::Assign;
        case AS_PLUS: return Zeta::AST::AssignStmt::Op::AddAssign;
        case AS_MINUS: return Zeta::AST::AssignStmt::Op::SubAssign;
        case AS_STAR: return Zeta::AST::AssignStmt::Op::MulAssign;
        case AS_DIV: return Zeta::AST::AssignStmt::Op::DivAssign;
        case AS_MOD: return Zeta::AST::AssignStmt::Op::ModAssign;
        case AS_BITAND: return Zeta::AST::AssignStmt::Op::BitAndAssign;
        case AS_BITOR: return Zeta::AST::AssignStmt::Op::BitOrAssign;
        case AS_BITXOR: return Zeta::AST::AssignStmt::Op::BitXorAssign;
        case AS_LSHIFT: return Zeta::AST::AssignStmt::Op::ShlAssign;
        case AS_RSHIFT: return Zeta::AST::AssignStmt::Op::ShrAssign;
        default: assert(false); return Zeta::AST::AssignStmt::Op::Assign; 
    }
}

Zeta::AST::BinaryExp::Op relop_to_binary_op(Relop relop) {
    switch(relop) {
        case RP_EQ: return Zeta::AST::BinaryExp::Op::Eq;
        case RP_NEQ: return Zeta::AST::BinaryExp::Op::Neq;
        case RP_LT: return Zeta::AST::BinaryExp::Op::Lt;
        case RP_GT: return Zeta::AST::BinaryExp::Op::Gt;
        case RP_LEQ: return Zeta::AST::BinaryExp::Op::Leq;
        case RP_GEQ: return Zeta::AST::BinaryExp::Op::Geq;
        case RP_IS: return Zeta::AST::BinaryExp::Op::Is;
        default: assert(false); return Zeta::AST::BinaryExp::Op::Eq; 
    }
}

bool boolean(const Zeta::AST::LiteralExp* exp){
    switch(exp->type){
        case Zeta::AST::LiteralExp::LiteralType::Int:
            return static_cast<const Zeta::AST::IntLitExp*>(exp)->get_value() != 0;
        case Zeta::AST::LiteralExp::LiteralType::Float:
            return static_cast<const Zeta::AST::FloatLitExp*>(exp)->value != 0.0;
        case Zeta::AST::LiteralExp::LiteralType::Str:
            return !static_cast<const Zeta::AST::StrLitExp*>(exp)->value.empty();
        case Zeta::AST::LiteralExp::LiteralType::Bool:
            return static_cast<const Zeta::AST::BoolLitExp*>(exp)->value;
        case Zeta::AST::LiteralExp::LiteralType::Null:
            return false;
        case Zeta::AST::LiteralExp::LiteralType::Array:
            return !static_cast<const Zeta::AST::ArrayLitExp*>(exp)->elements.empty();
        case Zeta::AST::LiteralExp::LiteralType::Map:
            return !static_cast<const Zeta::AST::MapLitExp*>(exp)->entries.empty();
        default:
            return true; // function literals are always truthy
    }
}

std::unique_ptr<Zeta::AST::IntLitExp> make_int_lit(uint64_t magnitude, int line, int column) {
    auto e = std::make_unique<Zeta::AST::IntLitExp>();
    e->line = line;
    e->column = column;
    if (magnitude <= static_cast<uint64_t>(INT64_MAX)) {
        e->value = static_cast<int64_t>(magnitude);
    } else if (magnitude == (uint64_t(1) << 63)) {
        e->value = std::numeric_limits<int64_t>::min();
        e->awaiting_negation = true;
    } else {
        REPORT_SEMANTIC_ERROR(line, column, "Integer literal out of range");
        e->value = 0;
    }
    return e;
}

std::unique_ptr<Zeta::AST::Exp> try_exp_fold(std::unique_ptr<Zeta::AST::Exp> exp) {
    if(!exp) return nullptr;
    int line = exp->line;
    int column = exp->column;
    auto make_int = [line, column](int64_t value) {
        auto out = std::make_unique<Zeta::AST::IntLitExp>();
        out->value = value;
        out->line = line;
        out->column = column;
        return out;
    };
    auto make_float = [line, column](double value) {
        auto out = std::make_unique<Zeta::AST::FloatLitExp>();
        out->value = value;
        out->line = line;
        out->column = column;
        return out;
    };
    auto make_str = [line, column](std::string value) {
        auto out = std::make_unique<Zeta::AST::StrLitExp>();
        out->value = std::move(value);
        out->line = line;
        out->column = column;
        return out;
    };
    auto make_bool = [line, column](bool value) {
        auto out = std::make_unique<Zeta::AST::BoolLitExp>();
        out->value = value;
        out->line = line;
        out->column = column;
        return out;
    };
    switch(exp->type) {
        case Zeta::AST::Exp::ExpType::Conditional: {
            auto* cond_exp = static_cast<Zeta::AST::ConditionalExp*>(exp.get());
            if(cond_exp->cond->type == Zeta::AST::Exp::ExpType::Literal){
                auto* literal_exp = static_cast<Zeta::AST::LiteralExp*>(cond_exp->cond.get());
                return boolean(literal_exp) ? std::move(cond_exp->then_branch) : std::move(cond_exp->else_branch);
            }
            return std::move(exp);
        }
        case Zeta::AST::Exp::ExpType::Binary: {
            auto* binary_exp = static_cast<Zeta::AST::BinaryExp*>(exp.get());
            if(binary_exp->left->type == Zeta::AST::Exp::ExpType::Literal && binary_exp->right->type == Zeta::AST::Exp::ExpType::Literal){
                auto* left_lit = static_cast<Zeta::AST::LiteralExp*>(binary_exp->left.get());
                auto* right_lit = static_cast<Zeta::AST::LiteralExp*>(binary_exp->right.get());

                const bool left_is_int = left_lit->type == Zeta::AST::LiteralExp::LiteralType::Int;
                const bool right_is_int = right_lit->type == Zeta::AST::LiteralExp::LiteralType::Int;
                const bool left_is_float = left_lit->type == Zeta::AST::LiteralExp::LiteralType::Float;
                const bool right_is_float = right_lit->type == Zeta::AST::LiteralExp::LiteralType::Float;
                const bool left_is_num = left_is_int || left_is_float;
                const bool right_is_num = right_is_int || right_is_float;

                int64_t left_int_val = 0;
                int64_t right_int_val = 0;
                if(left_is_int){
                    left_int_val = static_cast<const Zeta::AST::IntLitExp*>(left_lit)->get_value();
                }
                if(right_is_int){
                    right_int_val = static_cast<const Zeta::AST::IntLitExp*>(right_lit)->get_value();
                }

                if(binary_exp->op == Zeta::AST::BinaryExp::Op::And){
                    // NOTE: Consistent with the runtime short-circuit evaluation (see
                    // Translator::visit(BinaryExp)): when the left operand is false the result
                    // is the left operand, otherwise it is the right operand. The result is
                    // not necessarily a Bool.
                    return boolean(left_lit) ? std::move(binary_exp->right) : std::move(binary_exp->left);
                }
                if(binary_exp->op == Zeta::AST::BinaryExp::Op::Or){
                    // NOTE: Consistent with the runtime short-circuit evaluation: when the left
                    // operand is true the result is the left operand, otherwise it is the right
                    // operand. The result is not necessarily a Bool.
                    return boolean(left_lit) ? std::move(binary_exp->left) : std::move(binary_exp->right);
                }
                if(binary_exp->op == Zeta::AST::BinaryExp::Op::Is){
                    if(left_lit->type == right_lit->type){
                        switch (left_lit->type){
                            case Zeta::AST::LiteralExp::LiteralType::Int:
                                return make_bool(left_int_val == right_int_val);
                            case Zeta::AST::LiteralExp::LiteralType::Float:
                                return make_bool(static_cast<const Zeta::AST::FloatLitExp*>(left_lit)->value == static_cast<const Zeta::AST::FloatLitExp*>(right_lit)->value);
                            case Zeta::AST::LiteralExp::LiteralType::Str:
                                return make_bool(static_cast<const Zeta::AST::StrLitExp*>(left_lit)->value == static_cast<const Zeta::AST::StrLitExp*>(right_lit)->value);
                            case Zeta::AST::LiteralExp::LiteralType::Bool:
                                return make_bool(static_cast<const Zeta::AST::BoolLitExp*>(left_lit)->value == static_cast<const Zeta::AST::BoolLitExp*>(right_lit)->value);
                            case Zeta::AST::LiteralExp::LiteralType::Null:
                                return make_bool(true);
                            default:
                                return std::move(exp);
                        }
                    }
                    return make_bool(false);
                }

                if(left_is_num && right_is_num){
                    if(left_is_int && right_is_int){
                        const int64_t left_val = left_int_val;
                        const int64_t right_val = right_int_val;
                        switch(binary_exp->op){
                            case Zeta::AST::BinaryExp::Op::Add:
                                return make_int(left_val + right_val);
                            case Zeta::AST::BinaryExp::Op::Sub:
                                return make_int(left_val - right_val);
                            case Zeta::AST::BinaryExp::Op::Mul:
                                return make_int(left_val * right_val);
                            case Zeta::AST::BinaryExp::Op::Div:
                                if(right_val == 0){
                                    REPORT_SEMANTIC_ERROR(binary_exp->line, binary_exp->column, "Division by zero");
                                    return std::move(exp);
                                }
                                return make_int(left_val / right_val);
                            case Zeta::AST::BinaryExp::Op::Mod:
                                if(right_val == 0){
                                    REPORT_SEMANTIC_ERROR(binary_exp->line, binary_exp->column, "Modulo by zero");
                                    return std::move(exp);
                                }
                                return make_int(left_val % right_val);
                            case Zeta::AST::BinaryExp::Op::Eq:
                                return make_bool(left_val == right_val);
                            case Zeta::AST::BinaryExp::Op::Neq:
                                return make_bool(left_val != right_val);
                            case Zeta::AST::BinaryExp::Op::Lt:
                                return make_bool(left_val < right_val);
                            case Zeta::AST::BinaryExp::Op::Gt:
                                return make_bool(left_val > right_val);
                            case Zeta::AST::BinaryExp::Op::Leq:
                                return make_bool(left_val <= right_val);
                            case Zeta::AST::BinaryExp::Op::Geq:
                                return make_bool(left_val >= right_val);
                            case Zeta::AST::BinaryExp::Op::BitAnd:
                                return make_int(left_val & right_val);
                            case Zeta::AST::BinaryExp::Op::BitOr:
                                return make_int(left_val | right_val);
                            case Zeta::AST::BinaryExp::Op::BitXor:
                                return make_int(left_val ^ right_val);
                            case Zeta::AST::BinaryExp::Op::Shl:
                                return make_int(left_val << right_val);
                            case Zeta::AST::BinaryExp::Op::Shr:
                                return make_int(left_val >> right_val);
                            default:
                                break;
                        }
                    } else {
                        const double left_val = left_is_float
                            ? static_cast<const Zeta::AST::FloatLitExp*>(left_lit)->value
                            : static_cast<double>(left_int_val);
                        const double right_val = right_is_float
                            ? static_cast<const Zeta::AST::FloatLitExp*>(right_lit)->value
                            : static_cast<double>(right_int_val);
                        switch(binary_exp->op){
                            case Zeta::AST::BinaryExp::Op::Add:
                                return make_float(left_val + right_val);
                            case Zeta::AST::BinaryExp::Op::Sub:
                                return make_float(left_val - right_val);
                            case Zeta::AST::BinaryExp::Op::Mul:
                                return make_float(left_val * right_val);
                            case Zeta::AST::BinaryExp::Op::Div:
                                if(right_val == 0.0){
                                    REPORT_SEMANTIC_ERROR(binary_exp->line, binary_exp->column, "Division by zero");
                                    return std::move(exp);
                                }
                                return make_float(left_val / right_val);
                            case Zeta::AST::BinaryExp::Op::Eq:
                                return make_bool(left_val == right_val);
                            case Zeta::AST::BinaryExp::Op::Neq:
                                return make_bool(left_val != right_val);
                            case Zeta::AST::BinaryExp::Op::Lt:
                                return make_bool(left_val < right_val);
                            case Zeta::AST::BinaryExp::Op::Gt:
                                return make_bool(left_val > right_val);
                            case Zeta::AST::BinaryExp::Op::Leq:
                                return make_bool(left_val <= right_val);
                            case Zeta::AST::BinaryExp::Op::Geq:
                                return make_bool(left_val >= right_val);
                            default:
                                break;
                        }
                    }
                }

                if(left_lit->type == Zeta::AST::LiteralExp::LiteralType::Str && right_lit->type == Zeta::AST::LiteralExp::LiteralType::Str){
                    const auto& left_val = static_cast<const Zeta::AST::StrLitExp*>(left_lit)->value;
                    const auto& right_val = static_cast<const Zeta::AST::StrLitExp*>(right_lit)->value;
                    switch(binary_exp->op){
                        case Zeta::AST::BinaryExp::Op::Add:
                            return make_str(left_val + right_val);
                        case Zeta::AST::BinaryExp::Op::Eq:
                            return make_bool(left_val == right_val);
                        case Zeta::AST::BinaryExp::Op::Neq:
                            return make_bool(left_val != right_val);
                        default:
                            break;
                    }
                }

                if(left_lit->type == Zeta::AST::LiteralExp::LiteralType::Bool && right_lit->type == Zeta::AST::LiteralExp::LiteralType::Bool){
                    const bool left_val = static_cast<const Zeta::AST::BoolLitExp*>(left_lit)->value;
                    const bool right_val = static_cast<const Zeta::AST::BoolLitExp*>(right_lit)->value;
                    switch(binary_exp->op){
                        case Zeta::AST::BinaryExp::Op::Eq:
                            return make_bool(left_val == right_val);
                        case Zeta::AST::BinaryExp::Op::Neq:
                            return make_bool(left_val != right_val);
                        default:
                            break;
                    }
                }

                if(left_lit->type == Zeta::AST::LiteralExp::LiteralType::Null && right_lit->type == Zeta::AST::LiteralExp::LiteralType::Null){
                    switch(binary_exp->op){
                        case Zeta::AST::BinaryExp::Op::Eq:
                            return make_bool(true);
                        case Zeta::AST::BinaryExp::Op::Neq:
                            return make_bool(false);
                        default:
                            break;
                    }
                }
                if(binary_exp->op == Zeta::AST::BinaryExp::Op::Eq) {
                    return make_bool(false);
                } else if(binary_exp->op == Zeta::AST::BinaryExp::Op::Neq) {
                    return make_bool(true);
                }
                REPORT_SEMANTIC_ERROR(binary_exp->line, binary_exp->column, "Unsupported operand types for constant expression");
                return std::move(exp);
            }
            return std::move(exp);
        }
        case Zeta::AST::Exp::ExpType::Unary: {
            auto* unary_exp = static_cast<Zeta::AST::UnaryExp*>(exp.get());
            if(unary_exp->operand->type == Zeta::AST::Exp::ExpType::Literal){
                auto* literal_exp = static_cast<Zeta::AST::LiteralExp*>(unary_exp->operand.get());
                switch(unary_exp->op){
                    case Zeta::AST::UnaryExp::Op::Neg:
                        if(literal_exp->type == Zeta::AST::LiteralExp::LiteralType::Int){
                            auto* int_lit = static_cast<const Zeta::AST::IntLitExp*>(literal_exp);
                            if(int_lit->awaiting_negation){
                                return make_int(std::numeric_limits<int64_t>::min());
                            }
                            int64_t value = int_lit->get_value();
                            if(value == std::numeric_limits<int64_t>::min()){
                                REPORT_SEMANTIC_ERROR(unary_exp->line, unary_exp->column, "Integer overflow in constant expression");
                                return std::move(exp);
                            }
                            return make_int(-value);
                        }
                        if(literal_exp->type == Zeta::AST::LiteralExp::LiteralType::Float){
                            return make_float(-static_cast<const Zeta::AST::FloatLitExp*>(literal_exp)->value);
                        }
                        break;
                    case Zeta::AST::UnaryExp::Op::Not:
                        return make_bool(!boolean(literal_exp));
                    case Zeta::AST::UnaryExp::Op::BitNot:
                        if(literal_exp->type == Zeta::AST::LiteralExp::LiteralType::Int){
                            return make_int(~static_cast<const Zeta::AST::IntLitExp*>(literal_exp)->get_value());
                        }
                        break;
                    default:
                        break;
                }
                REPORT_SEMANTIC_ERROR(unary_exp->line, unary_exp->column, "Unsupported operand type for constant expression");
                return std::move(exp);
            }
            return std::move(exp);
        }
        case Zeta::AST::Exp::ExpType::Array: {
            auto* array_exp = static_cast<Zeta::AST::ArrayExp*>(exp.get());
            bool all_literal = true;
            for(const auto& elem : array_exp->elements){
                if(elem->type != Zeta::AST::Exp::ExpType::Literal){
                    all_literal = false;
                    break;
                }
            }
            if(all_literal){
                auto out = std::make_unique<Zeta::AST::ArrayLitExp>();
                out->line = line;
                out->column = column;
                for(auto& elem : array_exp->elements){
                    out->elements.push_back(std::unique_ptr<Zeta::AST::LiteralExp>(static_cast<Zeta::AST::LiteralExp*>(elem.release())));
                }
                return std::move(out);
            }
            return std::move(exp);
        }
        case Zeta::AST::Exp::ExpType::Map: {
            auto* map_exp = static_cast<Zeta::AST::MapExp*>(exp.get());
            bool all_literal = true;
            for(const auto& entry : map_exp->entries){
                if(entry.first->type != Zeta::AST::Exp::ExpType::Literal || entry.second->type != Zeta::AST::Exp::ExpType::Literal){
                    all_literal = false;
                    break;
                }
            }
            if(all_literal){
                auto out = std::make_unique<Zeta::AST::MapLitExp>();
                out->line = line;
                out->column = column;
                for(auto& entry : map_exp->entries){
                    out->entries.emplace_back(
                        std::unique_ptr<Zeta::AST::LiteralExp>(static_cast<Zeta::AST::LiteralExp*>(entry.first.release())),
                        std::unique_ptr<Zeta::AST::LiteralExp>(static_cast<Zeta::AST::LiteralExp*>(entry.second.release())));
                }
                return std::move(out);
            }
            return std::move(exp);
        }
        default: return std::move(exp);
    }
}

int64_t IntLitExp::get_value() const {
    if (awaiting_negation) {
        REPORT_SEMANTIC_ERROR(line, column, "Integer literal out of range");
    }
    return value;
}
