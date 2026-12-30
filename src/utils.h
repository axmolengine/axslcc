/****************************************************************************
 Copyright (c) 2026 Simdsoft Limited.

 https://axmol.dev/

 SPDX-License-Identifier: MIT
 ****************************************************************************/
#pragma once

#include "types.h"

#include <string>
#include <string_view>
#include <vector>

namespace axslcc::utils
{

// ============= String Utilities =============

std::string lower(std::string value);
std::vector<std::string> split(std::string_view value, char delim);
bool starts_with(std::string_view value, std::string_view prefix);

// ============= Argument Parsing =============

Target parse_target(std::string_view text);
Options parse_args(int argc, char** argv);
void print_help();
void print_version();

// ============= File I/O =============

std::string read_text_file(const fs::path& path);
void write_file(const fs::path& path, std::string_view data);
void write_depfile(const Options& options, const std::vector<fs::path>& outputs, const std::vector<fs::path>& includes);

// ============= Stage & Format Detection =============

// The shader stage comes from the filename: a _vs/_fs/_ps/_cs suffix.
ShaderStage classify(const fs::path& input);
bool is_hlsl_source(const fs::path& input);

// ============= Vertex Attribute Semantics =============

// Parses a full semantic string into {base name, index}.
// Returns {"", 0} for an empty semantic.
std::pair<std::string, uint16_t> parse_semantic(std::string_view semantic);

// ============= Path Utilities =============

fs::path output_path_for_target(const Options& options, const Target& target);

} // namespace axslcc::utils
