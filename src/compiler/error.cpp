#include "error.h"

#include <cstdarg>
#include <cstdio>
#include <iostream>
#include <sstream>

namespace Zeta {

CompileErrorCollector& CompileErrorCollector::get() {
    static CompileErrorCollector instance;
    return instance;
}

void CompileErrorCollector::add_error(const CompileError& error) {
    errors_.push_back(error);
}

bool CompileErrorCollector::has_errors() const {
    return !errors_.empty();
}

const std::vector<CompileError>& CompileErrorCollector::errors() const {
    return errors_;
}

void CompileErrorCollector::print_all() const {
    for (const auto& error : errors_) {
        std::cout << std::format("{}", error);
    }
    std::cout << std::format("Total errors: {}", errors_.size()) << std::endl;
}

std::string CompileErrorCollector::get_all_as_string() const {
    std::ostringstream result;
    for (const auto& error : errors_) {
        result << std::format("{}\n", error);
    }
    return result.str();
}

void CompileErrorCollector::clear() {
    errors_.clear();
}

} // namespace Zeta
