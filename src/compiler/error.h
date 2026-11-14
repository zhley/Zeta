#pragma once

#include <string>
#include <vector>
#include <format>

namespace Zeta {

struct CompileError {
    enum class Type {
        Lexical,
        Syntax,
        Semantic,
        System
    } type;
    int line;
    int column;
    std::string message;

    CompileError(Type type, int line, int column, const std::string& message)
        : type(type), line(line), column(column), message(message) {}
};

class CompileErrorCollector {
public:
    static CompileErrorCollector& get();

    void add_error(const CompileError& error);
    bool has_errors() const;
    const std::vector<CompileError>& errors() const;
    void print_all() const;
    std::string get_all_as_string() const;
    void clear();

private:
    CompileErrorCollector() = default;
    ~CompileErrorCollector() = default;

    std::vector<CompileError> errors_;
};

}

template <>
struct std::formatter<Zeta::CompileError> {
    constexpr auto parse(std::format_parse_context& ctx) {
        return ctx.begin(); 
    }
    template <typename FormatContext>
    auto format(const Zeta::CompileError& error, FormatContext& ctx) const {
        std::string type_str;
        switch (error.type) {
            case Zeta::CompileError::Type::Lexical: type_str = "Lexical"; break;
            case Zeta::CompileError::Type::Syntax: type_str = "Syntax"; break;
            case Zeta::CompileError::Type::Semantic: type_str = "Semantic"; break;
            case Zeta::CompileError::Type::System: type_str = "System"; break;
        }
        return std::format_to(ctx.out(), "[{} Error] Line {}, Column {}: {}", type_str, error.line, error.column, error.message);
    }
};

#define REPORT_LEXICAL_ERROR(line, column, msg, ...) Zeta::CompileErrorCollector::get().add_error(Zeta::CompileError(Zeta::CompileError::Type::Lexical, line, column, std::format(msg, ##__VA_ARGS__)))
#define REPORT_SYNTAX_ERROR(line, column, msg, ...) Zeta::CompileErrorCollector::get().add_error(Zeta::CompileError(Zeta::CompileError::Type::Syntax, line, column, std::format(msg, ##__VA_ARGS__)))
#define REPORT_SEMANTIC_ERROR(line, column, msg, ...) Zeta::CompileErrorCollector::get().add_error(Zeta::CompileError(Zeta::CompileError::Type::Semantic, line, column, std::format(msg, ##__VA_ARGS__)))
#define REPORT_SYSTEM_ERROR(msg, ...) Zeta::CompileErrorCollector::get().add_error(Zeta::CompileError(Zeta::CompileError::Type::System, 0, 0, std::format(msg, ##__VA_ARGS__)))
