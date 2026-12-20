%option yylineno
%option noyywrap never-interactive nounistd

%top {
    #include <stdint.h>
}

%{
    #include "syntax.tab.hpp"

    #include <assert.h>
    #include <string>
    #include <string.h>

    Relop text_to_relop(const char* op);
    uint64_t text_to_int(const char* text);
    double text_to_float(const char* text);
    std::string text_to_str(const char* text);
    AssignOp text_to_assign_op(const char* op);

    int yycolumn = 1;
    #define YY_USER_ACTION yycolumn += yyleng;

    #define YY_DECL Zeta::Parser::symbol_type yylex()

    static Zeta::Parser::location_type mk_loc() {
        Zeta::Parser::location_type loc;
        loc.begin.line = yylineno;
        loc.begin.column = yycolumn - yyleng;
        return loc;
    }
%}

NEWLINE     \n
BLANK       [ \t\r\v\f]+
SEMI        ;
DOT         \.
COMMA       ,
COLON       :
QMARK       \?
LP          \(
RP          \)
LB          \[
RB          \]
LC          \{
RC          \}
ASSIGN      =|\+=|-=|\*=|\/=|%=|&=|\|=|\^=|<<=|>>=
PLUS        \+
MINUS       -
STAR        \*
DIV         \/
MOD         \%
AND         &&
OR          \|\|
NOT         \!
BITAND      &
BITOR       \|
BITXOR      \^
BITNOT      ~
LSHIFT      <<
RSHIFT      >>
RELOP       ==|!=|<=|>=|<|>|is

ID          [a-zA-Z_][a-zA-Z0-9_]*

INT         0[bB][01](_?[01])*|0[oO][0-7](_?[0-7])*|0[xX][0-9a-fA-F](_?[0-9a-fA-f])*|[1-9](_?[0-9])*|0
FLOAT       [0-9]+(_?[0-9])*\.([0-9]+(_?[0-9])*)?([eE][+-]?[0-9]+(_?[0-9])*)?|[0-9]+(_?[0-9])*[eE][+-]?[0-9]+(_?[0-9])*
STR         \"(\\.|[^\"\n\\])*\"|\'(\\.|[^\'\n\\])*\'
BOOL        true|false
NULL_       null

VAR         var
LET         let
FN          fn
RETURN      return
IF          if
ELSE        else
WHILE       while
FOR         for
BREAK       break
CONTINUE    continue
CLASS       class
EXTENDS     extends
THIS        this
IMPORT      import
AS          as
SUPER       super

COMMMENT    (\/\/.*)|(\/\*([^*]|\*+[^\/])*\*\/)

%%
{NEWLINE}   { yycolumn = 1; }
{BLANK}     {}
{COMMMENT}  {}

{VAR}       { return Zeta::Parser::make_VAR(mk_loc()); }
{LET}       { return Zeta::Parser::make_LET(mk_loc()); }
{FN}        { return Zeta::Parser::make_FN(mk_loc()); }
{RETURN}    { return Zeta::Parser::make_RETURN(mk_loc()); }
{IF}        { return Zeta::Parser::make_IF(mk_loc()); }
{ELSE}      { return Zeta::Parser::make_ELSE(mk_loc()); }
{WHILE}     { return Zeta::Parser::make_WHILE(mk_loc()); }
{FOR}       { return Zeta::Parser::make_FOR(mk_loc()); }
{BREAK}     { return Zeta::Parser::make_BREAK(mk_loc()); }
{CONTINUE}  { return Zeta::Parser::make_CONTINUE(mk_loc()); }
{CLASS}     { return Zeta::Parser::make_CLASS(mk_loc()); }
{EXTENDS}   { return Zeta::Parser::make_EXTENDS(mk_loc()); }
{THIS}      { return Zeta::Parser::make_THIS(mk_loc()); }
{IMPORT}    { return Zeta::Parser::make_IMPORT(mk_loc()); }
{AS}        { return Zeta::Parser::make_AS(mk_loc()); }
{SUPER}     { return Zeta::Parser::make_SUPER(mk_loc()); }

{RELOP}     { return Zeta::Parser::make_RELOP(text_to_relop(yytext), mk_loc()); }
{AND}       { return Zeta::Parser::make_AND(mk_loc()); }
{OR}        { return Zeta::Parser::make_OR(mk_loc()); }
{LSHIFT}    { return Zeta::Parser::make_LSHIFT(mk_loc()); }
{RSHIFT}    { return Zeta::Parser::make_RSHIFT(mk_loc()); }
{SEMI}      { return Zeta::Parser::make_SEMI(mk_loc()); }
{DOT}       { return Zeta::Parser::make_DOT(mk_loc()); }
{COMMA}     { return Zeta::Parser::make_COMMA(mk_loc()); }
{COLON}     { return Zeta::Parser::make_COLON(mk_loc()); }
{QMARK}     { return Zeta::Parser::make_QMARK(mk_loc()); }
{LP}        { return Zeta::Parser::make_LP(mk_loc()); }
{RP}        { return Zeta::Parser::make_RP(mk_loc()); }
{LB}        { return Zeta::Parser::make_LB(mk_loc()); }
{RB}        { return Zeta::Parser::make_RB(mk_loc()); }
{LC}        { return Zeta::Parser::make_LC(mk_loc()); }
{RC}        { return Zeta::Parser::make_RC(mk_loc()); }
{ASSIGN}    { return Zeta::Parser::make_ASSIGN(text_to_assign_op(yytext), mk_loc()); }
{PLUS}      { return Zeta::Parser::make_PLUS(mk_loc()); }
{MINUS}     { return Zeta::Parser::make_MINUS(mk_loc()); }
{STAR}      { return Zeta::Parser::make_STAR(mk_loc()); }
{DIV}       { return Zeta::Parser::make_DIV(mk_loc()); }
{MOD}       { return Zeta::Parser::make_MOD(mk_loc()); }
{NOT}       { return Zeta::Parser::make_NOT(mk_loc()); }
{BITAND}    { return Zeta::Parser::make_BITAND(mk_loc()); }
{BITOR}     { return Zeta::Parser::make_BITOR(mk_loc()); }
{BITXOR}    { return Zeta::Parser::make_BITXOR(mk_loc()); }
{BITNOT}    { return Zeta::Parser::make_BITNOT(mk_loc()); }

{BOOL}      { return Zeta::Parser::make_BOOL(yytext[0] == 't', mk_loc()); }
{NULL_}     { return Zeta::Parser::make_NULL_(mk_loc()); }
{INT}       { return Zeta::Parser::make_INT(text_to_int(yytext), mk_loc()); }
{FLOAT}     { return Zeta::Parser::make_FLOAT(text_to_float(yytext), mk_loc()); }
{STR}       { return Zeta::Parser::make_STR(text_to_str(yytext), mk_loc()); }

{ID}        { return Zeta::Parser::make_ID(std::string(yytext), mk_loc()); }

<<EOF>>     { return Zeta::Parser::make_END(mk_loc()); }

.           { REPORT_LEXICAL_ERROR(yylineno, yycolumn, "Misterious character: '{}'", yytext); return Zeta::Parser::make_YYUNDEF(mk_loc()); }

%%

Relop text_to_relop(const char* op) {
    if (strcmp(op, "==") == 0) return RP_EQ;
    if (strcmp(op, "!=") == 0) return RP_NEQ;
    if (strcmp(op, "<") == 0) return RP_LT;
    if (strcmp(op, ">") == 0) return RP_GT;
    if (strcmp(op, "<=") == 0) return RP_LEQ;
    if (strcmp(op, ">=") == 0) return RP_GEQ;
    if (strcmp(op, "is") == 0) return RP_IS;
    assert(false && "Invalid relational operator");
    return RP_EQ;
}

uint64_t text_to_int(const char* text) {
    uint64_t value = 0;
    uint64_t base = 10;
    const char* p = text;
    if (p[0] == '0') {
        if (p[1] == 'b' || p[1] == 'B') {
            base = 2;
            p += 2;
        } else if (p[1] == 'o' || p[1] == 'O') {
            base = 8;
            p += 2;
        } else if (p[1] == 'x' || p[1] == 'X') {
            base = 16;
            p += 2;
        }
    }
    bool overflow = false;
    for (const char* q = p; *q; ++q) {
        if (*q == '_') continue;
        uint64_t digit;
        if (*q >= '0' && *q <= '9') digit = static_cast<uint64_t>(*q - '0');
        else if (*q >= 'a' && *q <= 'f') digit = static_cast<uint64_t>(*q - 'a' + 10);
        else if (*q >= 'A' && *q <= 'F') digit = static_cast<uint64_t>(*q - 'A' + 10);
        else {
            assert(false && "Invalid digit");
            digit = 0;
        }
        assert(digit < base && "Digit out of range for base");
        if (value > (~uint64_t(0) - digit) / base) {
            overflow = true;
            break;
        }
        value = value * base + digit;
    }
    if (overflow) {
        REPORT_LEXICAL_ERROR(yylineno, yycolumn - yyleng, "Integer literal '{}' out of range", text);
        return 0;
    }
    return value;
}

double text_to_float(const char* text) {
    char* normal = (char*)malloc(strlen(text) + 1);
    char* p = normal;
    for (const char* q = text; *q; ++q) {
        if (*q != '_') {
            *p = *q;
            ++p;
        }
    }
    *p = '\0';
    double result = strtod(normal, NULL);
    free(normal);
    return result;
}

std::string text_to_str(const char* text) {
    size_t len = strlen(text);
    std::string str;
    if (len >= 2) {
        str.reserve(len - 2);
    }
    for (size_t i = 1; i + 1 < len; ++i) {
        if (text[i] == '\\') {
            ++i;
            switch (text[i]) {
                case 'n': str.push_back('\n'); break;
                case 't': str.push_back('\t'); break;
                case 'r': str.push_back('\r'); break;
                case '\\': str.push_back('\\'); break;
                case '\'': str.push_back('\''); break;
                case '\"': str.push_back('\"'); break;
                default: REPORT_LEXICAL_ERROR(yylineno, yycolumn - yyleng, "Invalid escape sequence '\\{}' in string literal", text[i]); str.push_back('\\'); str.push_back(text[i]); break;
            }
        } else {
            str.push_back(text[i]);
        }
    }
    return str;
}

AssignOp text_to_assign_op(const char* op) {
    if (strcmp(op, "=") == 0) return AS_ASSIGN;
    if (strcmp(op, "+=") == 0) return AS_PLUS;
    if (strcmp(op, "-=") == 0) return AS_MINUS;
    if (strcmp(op, "*=") == 0) return AS_STAR;
    if (strcmp(op, "/=") == 0) return AS_DIV;
    if (strcmp(op, "%=") == 0) return AS_MOD;
    if (strcmp(op, "&=") == 0) return AS_BITAND;
    if (strcmp(op, "|=") == 0) return AS_BITOR;
    if (strcmp(op, "^=") == 0) return AS_BITXOR;
    if (strcmp(op, "<<=") == 0) return AS_LSHIFT;
    if (strcmp(op, ">>=") == 0) return AS_RSHIFT;
    assert(false && "Invalid assignment operator");
    return AS_ASSIGN;
}
