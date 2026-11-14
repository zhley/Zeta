#pragma once

#include <memory>
#include <string>

namespace Zeta {

struct Module;

std::unique_ptr<Module> compile_module(const std::string& path, std::string* out_error = nullptr);
void serialize_module(const Module* module, const std::string& path, std::string* out_error = nullptr);
std::unique_ptr<Module> deserialize_module(const std::string& path, std::string* out_error = nullptr);

void print_module(const Module* module, const std::string& path);

}
