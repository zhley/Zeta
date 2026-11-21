#pragma once

#include <memory>
#include <string>

namespace Zeta {

struct Module;

/**
 * @brief Compiles a Zeta source file into a module.
 *
 * The returned module can be passed to VM::load_module(). Compilation does not depend on
 * any VM instance, and the module name is derived from the canonical source path with its
 * extension removed.
 *
 * @param path Path of the source file to compile.
 * @param out_error Optional; on failure receives all compile errors as a single string.
 *        When nullptr, the errors are printed to stdout instead.
 * @return The compiled module, or nullptr on failure.
 */
std::unique_ptr<Module> compile_module(const std::string& path, std::string* out_error = nullptr);

/**
 * @brief Serializes a compiled module to a bytecode file.
 * @param module Module to serialize; it must not be null.
 * @param path Destination path of the bytecode file.
 * @param out_error Optional; on failure receives the error message.
 */
void serialize_module(const Module* module, const std::string& path, std::string* out_error = nullptr);

/**
 * @brief Loads a module from a bytecode file.
 *
 * The bytecode file must have been produced by serialize_module() with a compatible
 * version of the compiler.
 *
 * @param path Path of the bytecode file to load.
 * @param out_error Optional; on failure receives the error message, and the message is
 *        discarded when it is nullptr.
 * @return The deserialized module, or nullptr on failure.
 */
std::unique_ptr<Module> deserialize_module(const std::string& path, std::string* out_error = nullptr);

void print_module(const Module* module, const std::string& path);

}
