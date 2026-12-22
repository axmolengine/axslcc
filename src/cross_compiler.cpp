/****************************************************************************
 Copyright (c) 2026 Simdsoft Limited.

 https://axmol.dev/

 SPDX-License-Identifier: MIT
 ****************************************************************************/
#include "cross_compiler.h"
#include "spirv_compiler.h"
#include "utils.h"

#include "spirv_cross.hpp"
#include "spirv_glsl.hpp"
#include "spirv_hlsl.hpp"
#include "spirv_msl.hpp"

#include <algorithm>
#include <fmt/format.h>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace axslcc::cross
{

namespace
{

constexpr uint32_t kD3D11SamplerSlotCount = 16;

bool is_d3d11_target(const Target& target)
{
    return target.lang == axslc::SHADER_LANG_HLSL && target.profile == 50;
}

uint32_t get_decoration_or_zero(spirv_cross::CompilerGLSL& compiler, spirv_cross::ID id, spv::Decoration decoration)
{
    return compiler.has_decoration(id, decoration) ? compiler.get_decoration(id, decoration) : 0;
}

uint32_t sampler_array_count(spirv_cross::CompilerGLSL& compiler, const spirv_cross::Resource& sampler)
{
    auto& type = compiler.get_type(sampler.type_id);
    return type.array.empty() ? 1 : type.array.front();
}

void compact_d3d11_sampler_bindings(spirv_cross::CompilerGLSL& compiler)
{
    auto resources = compiler.get_shader_resources();
    std::vector<spirv_cross::Resource> samplers(resources.separate_samplers.begin(),
                                                resources.separate_samplers.end());

    std::sort(samplers.begin(), samplers.end(), [&](const auto& a, const auto& b) {
        const auto a_set = get_decoration_or_zero(compiler, a.id, spv::DecorationDescriptorSet);
        const auto b_set = get_decoration_or_zero(compiler, b.id, spv::DecorationDescriptorSet);
        if (a_set != b_set)
            return a_set < b_set;

        const auto a_binding = get_decoration_or_zero(compiler, a.id, spv::DecorationBinding);
        const auto b_binding = get_decoration_or_zero(compiler, b.id, spv::DecorationBinding);
        if (a_binding != b_binding)
            return a_binding < b_binding;

        return a.name < b.name;
    });

    uint32_t slot = 0;
    for (const auto& sampler : samplers)
    {
        const auto count = sampler_array_count(compiler, sampler);
        if (slot + count > kD3D11SamplerSlotCount)
            throw std::runtime_error(fmt::format("D3D11 supports at most {} active samplers per shader stage",
                                                 kD3D11SamplerSlotCount));

        compiler.set_decoration(sampler.id, spv::DecorationBinding, slot);
        slot += count;
    }
}

// GLSL/ESSL subclass that avoids emitting StructType(...) constructors and
// whole row-major matrix-array assignments for structs referenced in
// layout(row_major) buffer blocks. NVIDIA's OpenGL GLSL compiler treats matrix
// members of such structs as transposed inside constructor signatures (failing
// with C7011 for non-square matrices / C1066 for matrix arrays / C1035 for
// array assignments, and silently mis-transposing square matrices), whereas
// member-by-member assignments compile and convert row-major layout accurately.
class AxmolCompilerGLSL final : public spirv_cross::CompilerGLSL
{
public:
    using spirv_cross::CompilerGLSL::CompilerGLSL;

protected:
    void emit_instruction(const spirv_cross::Instruction& instruction) override
    {
        auto ops    = stream(instruction);
        auto opcode = static_cast<spv::Op>(instruction.op);
        uint32_t length = instruction.length;

        if (opcode == spv::OpCompositeConstruct &&
            backend.force_gl_in_out_block && backend.native_row_major_matrix && !is_legacy() &&
            length >= 2)
        {
            const uint32_t result_type = ops[0];
            const uint32_t id          = ops[1];
            const uint32_t* elems      = &ops[2];
            const uint32_t elem_count  = length - 2;

            if (abort_payloads.find(id) == abort_payloads.end())
            {
                auto& out_type = get<spirv_cross::SPIRType>(result_type);
                if (out_type.basetype == spirv_cross::SPIRType::Struct && out_type.array.empty() &&
                    !type_is_empty(out_type) && struct_has_row_major_matrix(out_type))
                {
                    emit_uninitialized_temporary_expression(result_type, id);
                    const auto* canonical =
                        out_type.type_alias ? &get<spirv_cross::SPIRType>(out_type.type_alias) : &out_type;
                    const auto tmp_name = to_name(id);

                    for (uint32_t i = 0; i < elem_count && i < static_cast<uint32_t>(out_type.member_types.size()); ++i)
                    {
                        const auto& member_type = get<spirv_cross::SPIRType>(out_type.member_types[i]);
                        if (type_is_empty(member_type))
                            continue;

                        auto member_lhs = spirv_cross::join(tmp_name, ".", to_member_name(out_type, i));
                        const auto* member_base = &member_type;
                        while (!member_base->array.empty() && member_base->parent_type)
                            member_base = &get<spirv_cross::SPIRType>(member_base->parent_type);

                        const bool is_rm_mat_arr =
                            !member_type.array.empty() && is_matrix(*member_base) &&
                            combined_decoration_for_member(*canonical, i).get(spv::DecorationRowMajor);

                        auto* subc = maybe_get<spirv_cross::SPIRConstant>(elems[i]);
                        if (subc && !(subc->specialization && !expression_is_forwarded(elems[i])) &&
                            (struct_has_row_major_matrix(member_type) || is_rm_mat_arr))
                        {
                            emit_row_major_constant_store(member_lhs, *subc, member_type, 0);
                        }
                        else if (is_rm_mat_arr)
                        {
                            auto rhs_expr = to_unpacked_expression(elems[i]);
                            begin_scope();
                            statement(variable_decl(expression_type(elems[i]), "spvRowMajorStore"), " = ", rhs_expr, ";");
                            emit_row_major_array_store(member_lhs, "spvRowMajorStore", member_type, 0);
                            end_scope();
                        }
                        else
                        {
                            statement(member_lhs, " = ", to_unpacked_expression(elems[i]), ";");
                        }
                        inherit_expression_dependencies(id, elems[i]);
                    }
                    return;
                }
            }
        }

        spirv_cross::CompilerGLSL::emit_instruction(instruction);
    }

    void emit_store_statement(uint32_t lhs_expression, uint32_t rhs_expression) override
    {
        if (unroll_row_major_store(lhs_expression, rhs_expression))
            return;
        spirv_cross::CompilerGLSL::emit_store_statement(lhs_expression, rhs_expression);
    }

private:
    bool struct_has_row_major_matrix(const spirv_cross::SPIRType& type) const
    {
        const auto* base = &type;
        while (base->pointer && base->parent_type)
            base = &get<spirv_cross::SPIRType>(base->parent_type);
        while (!base->array.empty() && base->parent_type)
            base = &get<spirv_cross::SPIRType>(base->parent_type);
        if (base->type_alias)
            base = &get<spirv_cross::SPIRType>(base->type_alias);
        if (base->basetype != spirv_cross::SPIRType::Struct)
            return false;

        for (uint32_t i = 0; i < static_cast<uint32_t>(base->member_types.size()); ++i)
        {
            if (combined_decoration_for_member(*base, i).get(spv::DecorationRowMajor))
                return true;
            const auto& member_type = get<spirv_cross::SPIRType>(base->member_types[i]);
            if (member_type.basetype == spirv_cross::SPIRType::Struct && struct_has_row_major_matrix(member_type))
                return true;
        }
        return false;
    }

    void emit_row_major_array_store(const std::string& lhs, const std::string& rhs,
                                    const spirv_cross::SPIRType& type, uint32_t depth)
    {
        if (options.flatten_multidimensional_arrays)
        {
            std::string total_size;
            for (auto i = static_cast<uint32_t>(type.array.size()); i; --i)
            {
                total_size += enclose_expression(to_array_size(type, i - 1));
                if (i > 1)
                    total_size += " * ";
            }
            auto idx = spirv_cross::join("spvIdx", depth);
            statement("for (int ", idx, " = 0; ", idx, " < int(", total_size, "); ", idx, "++)");
            begin_scope();
            statement(lhs, "[", idx, "] = ", rhs, "[", idx, "];");
            end_scope();
        }
        else
        {
            std::string lhs_indexed = lhs;
            std::string rhs_indexed = rhs;
            for (auto d = static_cast<uint32_t>(type.array.size()); d; --d)
            {
                auto idx      = spirv_cross::join("spvIdx", depth + (static_cast<uint32_t>(type.array.size()) - d));
                auto dim_size = to_array_size(type, d - 1);
                statement("for (int ", idx, " = 0; ", idx, " < int(", dim_size, "); ", idx, "++)");
                begin_scope();
                lhs_indexed += spirv_cross::join("[", idx, "]");
                rhs_indexed += spirv_cross::join("[", idx, "]");
            }
            statement(lhs_indexed, " = ", rhs_indexed, ";");
            for (uint32_t d = 0; d < static_cast<uint32_t>(type.array.size()); ++d)
                end_scope();
        }
    }

    void emit_row_major_flattened_constant_store(const std::string& lhs, const spirv_cross::SPIRConstant& c,
                                                 const spirv_cross::SPIRType& type, uint32_t& linear_idx,
                                                 uint32_t depth)
    {
        if (!type.array.empty() && !c.subconstants.empty())
        {
            const auto& sub_type = get<spirv_cross::SPIRType>(type.parent_type);
            const size_t n       = c.replicated ? static_cast<size_t>(type.array.back()) : c.subconstants.size();
            for (size_t i = 0; i < n; ++i)
            {
                const uint32_t sub_id = c.subconstants[c.replicated ? 0 : i];
                if (auto* sub_c = maybe_get<spirv_cross::SPIRConstant>(sub_id))
                    emit_row_major_flattened_constant_store(lhs, *sub_c, sub_type, linear_idx, depth + 1);
                else if (auto* op = maybe_get<spirv_cross::SPIRConstantOp>(sub_id))
                    statement(lhs, "[", linear_idx++, "] = ", constant_op_expression(*op), ";");
                else
                    statement(lhs, "[", linear_idx++, "] = ", to_name(sub_id), ";");
            }
        }
        else
        {
            emit_row_major_constant_store(spirv_cross::join(lhs, "[", linear_idx++, "]"), c, type, depth + 1);
        }
    }

    void emit_row_major_constant_store(const std::string& lhs, const spirv_cross::SPIRConstant& c,
                                       const spirv_cross::SPIRType& type, uint32_t depth)
    {
        if (!type.array.empty())
        {
            if (c.subconstants.empty())
            {
                statement(lhs, " = ", constant_expression(c), ";");
                return;
            }
            if (options.flatten_multidimensional_arrays && type.array.size() > 1)
            {
                uint32_t linear_idx = 0;
                emit_row_major_flattened_constant_store(lhs, c, type, linear_idx, depth);
                return;
            }

            const auto& elem_type    = get<spirv_cross::SPIRType>(type.parent_type);
            const size_t num_elements = c.replicated ? static_cast<size_t>(type.array.back()) : c.subconstants.size();
            for (size_t i = 0; i < num_elements; ++i)
            {
                const uint32_t elem_id = c.subconstants[c.replicated ? 0 : i];
                auto elem_lhs          = spirv_cross::join(lhs, "[", i, "]");
                if (auto* op = maybe_get<spirv_cross::SPIRConstantOp>(elem_id))
                    statement(elem_lhs, " = ", constant_op_expression(*op), ";");
                else if (maybe_get<spirv_cross::SPIRUndef>(elem_id) != nullptr)
                    statement(elem_lhs, " = ", to_name(elem_id), ";");
                else
                {
                    auto& subc = get<spirv_cross::SPIRConstant>(elem_id);
                    if (subc.specialization && !expression_is_forwarded(elem_id))
                        statement(elem_lhs, " = ", to_name(elem_id), ";");
                    else
                        emit_row_major_constant_store(elem_lhs, subc, elem_type, depth + 1);
                }
            }
            return;
        }

        if (type.basetype == spirv_cross::SPIRType::Struct && !c.subconstants.empty())
        {
            const auto* canonical = type.type_alias ? &get<spirv_cross::SPIRType>(type.type_alias) : &type;
            for (uint32_t i = 0;
                 i < static_cast<uint32_t>(type.member_types.size()) && i < static_cast<uint32_t>(c.subconstants.size());
                 ++i)
            {
                const auto& member_type = get<spirv_cross::SPIRType>(type.member_types[i]);
                if (type_is_empty(member_type))
                    continue;

                auto member_lhs        = spirv_cross::join(lhs, ".", to_member_name(type, i));
                const uint32_t elem_id = c.subconstants[i];
                if (auto* op = maybe_get<spirv_cross::SPIRConstantOp>(elem_id))
                {
                    statement(member_lhs, " = ", constant_op_expression(*op), ";");
                    continue;
                }
                if (maybe_get<spirv_cross::SPIRUndef>(elem_id) != nullptr)
                {
                    statement(member_lhs, " = ", to_name(elem_id), ";");
                    continue;
                }

                auto& subc = get<spirv_cross::SPIRConstant>(elem_id);
                if (subc.specialization && !expression_is_forwarded(elem_id))
                {
                    statement(member_lhs, " = ", to_name(elem_id), ";");
                    continue;
                }

                const auto* member_base = &member_type;
                while (!member_base->array.empty() && member_base->parent_type)
                    member_base = &get<spirv_cross::SPIRType>(member_base->parent_type);

                const bool need_recurse =
                    struct_has_row_major_matrix(member_type) ||
                    (!member_type.array.empty() && is_matrix(*member_base) &&
                     combined_decoration_for_member(*canonical, i).get(spv::DecorationRowMajor));
                if (need_recurse)
                    emit_row_major_constant_store(member_lhs, subc, member_type, depth + 1);
                else
                    statement(member_lhs, " = ", constant_expression(subc), ";");
            }
            return;
        }

        statement(lhs, " = ", constant_expression(c), ";");
    }

    bool unroll_row_major_store(uint32_t target_id, uint32_t source_id)
    {
        if (!backend.force_gl_in_out_block || !backend.native_row_major_matrix || is_legacy())
            return false;

        auto& lhs_ptr_type  = expression_type(target_id);
        const auto& lhs_type = lhs_ptr_type.pointer ? get_pointee_type(lhs_ptr_type) : lhs_ptr_type;
        auto& rhs_type      = expression_type(source_id);

        const auto* elem_base = &lhs_type;
        while (!elem_base->array.empty() && elem_base->parent_type)
            elem_base = &get<spirv_cross::SPIRType>(elem_base->parent_type);

        const bool is_row_major_struct =
            struct_has_row_major_matrix(lhs_type) || struct_has_row_major_matrix(rhs_type);
        bool is_row_major_matrix_array = false;
        if (!lhs_type.array.empty() && is_matrix(*elem_base))
        {
            if (auto* var = maybe_get_backing_variable(target_id))
                is_row_major_matrix_array = struct_has_row_major_matrix(get<spirv_cross::SPIRType>(var->basetype));
        }

        if (auto* c = maybe_get<spirv_cross::SPIRConstant>(source_id);
            c && !(c->specialization && !expression_is_forwarded(source_id)) &&
            (is_row_major_struct || is_row_major_matrix_array))
        {
            handle_store_to_invariant_variable(target_id, source_id);
            auto lhs = to_dereferenced_expression(target_id);
            if (is_descriptor_non_uniform(target_id))
                convert_non_uniform_expression(lhs, target_id);
            emit_row_major_constant_store(lhs, *c, lhs_type, 0);
            register_write(target_id);
            return true;
        }

        if (is_row_major_matrix_array)
        {
            handle_store_to_invariant_variable(target_id, source_id);
            auto lhs = to_dereferenced_expression(target_id);
            if (is_descriptor_non_uniform(target_id))
                convert_non_uniform_expression(lhs, target_id);
            auto rhs = to_pointer_expression(source_id);

            begin_scope();
            statement(variable_decl(rhs_type, "spvRowMajorStore"), " = ", rhs, ";");
            emit_row_major_array_store(lhs, "spvRowMajorStore", lhs_type, 0);
            end_scope();
            register_write(target_id);
            return true;
        }

        return false;
    }
};

// MSL subclass that transposes non-native row-major matrix members when
// constructing whole buffer-backed structs (both OpConstantComposite and
// OpCompositeConstruct), matching the transposed physical matrix type MSL uses
// for buffer-backed row-major matrices.
class AxmolCompilerMSL final : public spirv_cross::CompilerMSL
{
public:
    using spirv_cross::CompilerMSL::CompilerMSL;

protected:
    std::string constant_expression(const spirv_cross::SPIRConstant& c, bool inside_block_like_struct_scope = false,
                                    bool inside_struct_scope = false) override
    {
        auto& type = get<spirv_cross::SPIRType>(c.constant_type);
        if (c.subconstants.empty() || !struct_has_non_native_row_major_matrix_member(type))
            return spirv_cross::CompilerMSL::constant_expression(c, inside_block_like_struct_scope, inside_struct_scope);

        std::string res = backend.use_typed_initializer_list ? (type_to_glsl_constructor(type) + "{ ") : "{ ";
        const size_t num_elements = c.subconstants.size();
        for (size_t i = 0; i < num_elements; ++i)
        {
            const uint32_t elem = c.subconstants[i];
            if (auto* op = maybe_get<spirv_cross::SPIRConstantOp>(elem))
            {
                res += constant_op_expression(*op);
            }
            else if (maybe_get<spirv_cross::SPIRUndef>(elem) != nullptr)
            {
                res += to_name(elem);
            }
            else
            {
                auto& subc = get<spirv_cross::SPIRConstant>(elem);
                if (subc.specialization && !expression_is_forwarded(elem))
                {
                    res += to_name(elem);
                }
                else
                {
                    const auto member_index      = static_cast<uint32_t>(i);
                    const bool member_block_like = has_member_decoration(type.self, member_index, spv::DecorationOffset);
                    const auto& elem_type        = get<spirv_cross::SPIRType>(subc.constant_type);
                    auto expr                    = constant_expression(subc, member_block_like, true);
                    if (is_matrix(elem_type) && !is_array(elem_type) &&
                        member_is_non_native_row_major_matrix(type, member_index))
                        expr = spirv_cross::join("transpose(", expr, ")");
                    res += expr;
                }
            }

            if (i != num_elements - 1)
                res += ", ";
        }
        res += " }";
        return res;
    }

    void emit_instruction(const spirv_cross::Instruction& instruction) override
    {
        auto ops        = stream(instruction);
        auto opcode     = static_cast<spv::Op>(instruction.op);
        uint32_t length = instruction.length;

        if (opcode == spv::OpCompositeConstruct && length >= 2)
        {
            const uint32_t result_type = ops[0];
            const uint32_t id          = ops[1];
            const uint32_t* elems      = &ops[2];
            const uint32_t elem_count  = length - 2;

            if (abort_payloads.find(id) == abort_payloads.end())
            {
                auto& out_type = get<spirv_cross::SPIRType>(result_type);
                if (struct_has_non_native_row_major_matrix_member(out_type))
                {
                    bool forward = backend.can_declare_struct_inline;
                    for (uint32_t i = 0; i < elem_count; ++i)
                        forward = forward && should_forward(elems[i]);

                    std::string constructor_op =
                        backend.use_typed_initializer_list ? (type_to_glsl_constructor(out_type) + "{ ") : "{ ";
                    for (uint32_t i = 0; i < elem_count; ++i)
                    {
                        if (i)
                            constructor_op += ", ";

                        const bool uses_buffer_offset = has_member_decoration(out_type.self, i, spv::DecorationOffset);
                        const bool uses_packed        = has_extended_member_decoration(
                            out_type.self, i, spirv_cross::SPIRVCrossDecorationPhysicalTypePacked);
                        auto subop = to_composite_constructor_expression(out_type, elems[i], uses_buffer_offset,
                                                                         uses_packed);

                        const auto& elem_type = expression_type(elems[i]);
                        if (is_matrix(elem_type) && !is_array(elem_type) &&
                            member_is_non_native_row_major_matrix(out_type, i))
                            subop = spirv_cross::join("transpose(", subop, ")");
                        constructor_op += subop;
                    }
                    constructor_op += " }";

                    emit_op(result_type, id, constructor_op, forward);
                    for (uint32_t i = 0; i < elem_count; ++i)
                        inherit_expression_dependencies(id, elems[i]);
                    return;
                }
            }
        }

        spirv_cross::CompilerMSL::emit_instruction(instruction);
    }

private:
    bool struct_has_non_native_row_major_matrix_member(const spirv_cross::SPIRType& type)
    {
        if (type.basetype != spirv_cross::SPIRType::Struct || !type.array.empty())
            return false;
        for (uint32_t i = 0; i < static_cast<uint32_t>(type.member_types.size()); ++i)
        {
            const auto& member_type = get<spirv_cross::SPIRType>(type.member_types[i]);
            if (is_matrix(member_type) && !is_array(member_type) && member_is_non_native_row_major_matrix(type, i))
                return true;
        }
        return false;
    }
};

std::unique_ptr<spirv_cross::CompilerGLSL> make_cross_compiler(const Target& target, const std::vector<uint32_t>& spirv)
{
    if (target.lang == axslc::SHADER_LANG_HLSL)
        return std::make_unique<spirv_cross::CompilerHLSL>(spirv);
    if (target.lang == axslc::SHADER_LANG_MSL)
        return std::make_unique<AxmolCompilerMSL>(spirv);
    return std::make_unique<AxmolCompilerGLSL>(spirv);
}

} // namespace

std::string cross_compile(const Target& target, const std::vector<uint32_t>& spirv,
                          const Options& options,
                          std::vector<UniformBlockNameOverride>* uniform_block_names)
{
    auto compiler = make_cross_compiler(target, spirv);
    auto spv_options = compiler->get_common_options();
    spv_options.flatten_multidimensional_arrays = true;

    if (target.lang == axslc::SHADER_LANG_ESSL || target.lang == axslc::SHADER_LANG_GLSL) {
        // Save original separate image names before building combined samplers
        auto pre_resources = compiler->get_shader_resources();
        std::unordered_map<uint32_t, std::string> image_names;
        for (const auto& img : pre_resources.separate_images)
            image_names[img.id] = compiler->get_name(img.id);

        compiler->build_combined_image_samplers();

        // Restore original image names for combined samplers (SPIRV-Cross
        // auto-generates names like _255, but axmol C++ looks up e.g. "u_tex0")
        for (const auto& combined : compiler->get_combined_image_samplers()) {
            auto it = image_names.find(combined.image_id);
            if (it != image_names.end() && !it->second.empty())
                compiler->set_name(combined.combined_id, it->second);
        }

        // GLSL 3.3/ESSL 3.0 link stage interfaces by name. Use DXC's exact
        // UserSemantic decoration as that name; no generated naming convention
        // becomes part of the shader ABI. Keep vertex attributes on their raw
        // compiler-local names so COLOR0 input/output cannot collide.
        if (utils::is_hlsl_source(options.input))
        {
            auto post_resources = compiler->get_shader_resources();
            const auto model = compiler->get_execution_model();
            const auto apply_semantic_name = [&](const spirv_cross::Resource& resource) {
                auto semantic = compiler->get_decoration_string(
                    resource.id, spv::DecorationHlslSemanticGOOGLE);
                if (!semantic.empty())
                    compiler->set_name(resource.id, semantic);
            };

            if (model == spv::ExecutionModelVertex)
            {
                for (const auto& r : post_resources.stage_inputs)
                    compiler->unset_decoration(r.id, spv::DecorationHlslSemanticGOOGLE);
                for (const auto& r : post_resources.stage_outputs)
                    apply_semantic_name(r);
            }
            else if (model == spv::ExecutionModelFragment)
            {
                for (const auto& r : post_resources.stage_inputs)
                    apply_semantic_name(r);
            }
        }
    }

    if (target.lang == axslc::SHADER_LANG_ESSL) {
        spv_options.es = true;
        spv_options.version = target.profile;
        // Match axmol v3 pre-HLSL-migration behavior: fragment shaders default
        // to highp for both float and int, rather than spirv-cross's stock
        // defaults (mediump float / highp int).
        spv_options.fragment.default_float_precision = spirv_cross::CompilerGLSL::Options::Highp;
        spv_options.fragment.default_int_precision = spirv_cross::CompilerGLSL::Options::Highp;
    } else if (target.lang == axslc::SHADER_LANG_GLSL) {
        spv_options.es = false;
        spv_options.version = target.profile;
        spv_options.enable_420pack_extension = false;
    } else if (target.lang == axslc::SHADER_LANG_HLSL) {
        auto* hlsl = static_cast<spirv_cross::CompilerHLSL*>(compiler.get());
        auto hlsl_options = hlsl->get_hlsl_options();
        hlsl_options.shader_model = target.profile;
        hlsl_options.point_size_compat = true;
        hlsl_options.point_coord_compat = true;
        hlsl_options.flatten_matrix_vertex_input_semantics = true;
        hlsl_options.user_semantic = false;
        hlsl->set_hlsl_options(hlsl_options);

        if (uint32_t builtin = hlsl->remap_num_workgroups_builtin()) {
            hlsl->set_decoration(builtin, spv::DecorationDescriptorSet, 0);
            hlsl->set_decoration(builtin, spv::DecorationBinding, 0);
        }

        if (is_d3d11_target(target))
            compact_d3d11_sampler_bindings(*compiler);

        auto resources = compiler->get_shader_resources();
        const auto model = compiler->get_execution_model();

        const auto require_semantic = [&](std::string_view semantic, std::string_view input_name) {
            if (semantic.empty())
            {
                throw std::runtime_error(fmt::format(
                    "missing HLSL semantic for vertex input '{}' when emitting HLSL target",
                    input_name));
            }

            return utils::parse_semantic(semantic);
        };

        if (model == spv::ExecutionModelVertex) {
            for (const auto& r : resources.stage_inputs) {
                auto& type = compiler->get_type(r.type_id);
                uint32_t base_loc = compiler->get_decoration(r.id, spv::DecorationLocation);
                auto sem = compiler->get_decoration_string(r.id, spv::DecorationHlslSemanticGOOGLE);
                auto input_name = compiler->get_name(r.id);
                if (input_name.empty())
                    input_name = compiler->get_fallback_name(r.id);

                if (type.columns > 1 && type.columns <= 4) {
                    auto [name, idx] = require_semantic(sem, input_name);
                    for (uint32_t col = 0; col < type.columns; ++col)
                        hlsl->add_vertex_attribute_remap({
                            base_loc + col,
                            fmt::format("{}{}", name, idx + col)
                        });
                } else if (type.member_types.size() > 0) {
                    bool all_same_float4 = true;
                    bool any_extra_sem = false;
                    std::string base_name;
                    uint16_t base_idx = 0;

                    for (uint32_t mi = 0; mi < type.member_types.size(); ++mi) {
                        auto& mtype = compiler->get_type(type.member_types[mi]);
                        if (mtype.vecsize != 4 || mtype.columns != 1) {
                            all_same_float4 = false;
                            break;
                        }

                        auto msem = compiler->get_member_decoration_string(
                            type.self, mi, spv::DecorationHlslSemanticGOOGLE);
                        if (mi > 0 && !msem.empty())
                            any_extra_sem = true;
                        if (mi == 0)
                        {
                            auto member_name = compiler->get_member_name(type.self, mi);
                            std::tie(base_name, base_idx) = require_semantic(msem, member_name);
                        }
                    }

                    if (all_same_float4 && type.member_types.size() == 4 && !any_extra_sem) {
                        for (uint32_t mi = 0; mi < type.member_types.size(); ++mi) {
                            uint32_t loc = compiler->get_member_decoration(
                                type.self, mi, spv::DecorationLocation);
                            hlsl->add_vertex_attribute_remap({
                                loc,
                                fmt::format("{}{}", base_name, base_idx + mi)
                            });
                        }
                    } else {
                        for (uint32_t mi = 0; mi < type.member_types.size(); ++mi) {
                            uint32_t loc = compiler->get_member_decoration(
                                type.self, mi, spv::DecorationLocation);
                            auto msem = compiler->get_member_decoration_string(
                                type.self, mi, spv::DecorationHlslSemanticGOOGLE);
                            auto member_name = compiler->get_member_name(type.self, mi);
                            auto [name, idx] = require_semantic(msem, member_name);
                            hlsl->add_vertex_attribute_remap({
                                loc,
                                fmt::format("{}{}", name, idx)
                            });
                        }
                    }
                } else {
                    auto [name, idx] = require_semantic(sem, input_name);
                    hlsl->add_vertex_attribute_remap({
                        base_loc,
                        fmt::format("{}{}", name, idx)
                    });
                }
            }
        }

    } else if (target.lang == axslc::SHADER_LANG_MSL) {
        auto* msl = static_cast<spirv_cross::CompilerMSL*>(compiler.get());
        auto msl_options = msl->get_msl_options();
        msl_options.platform = options.msl_ios
            ? spirv_cross::CompilerMSL::Options::iOS
            : spirv_cross::CompilerMSL::Options::macOS;
        msl_options.ios_support_base_vertex_instance = true;
        msl_options.enable_decoration_binding = true;
        // Metal's [[vertex_id]]/[[instance_id]] are already zero-based, so do
        // not enable base index zero: SPIRV-Cross would emit
        // (gl_VertexIndex - gl_BaseVertex) / (gl_InstanceIndex - gl_BaseInstance)
        // but omit the [[base_vertex]]/[[base_instance]] arguments, producing
        // MSL that fails to compile.
        msl_options.enable_base_index_zero = false;
        msl_options.msl_version = static_cast<uint32_t>(target.profile);
        msl->set_msl_options(msl_options);

        // MSL shares a single [[buffer(N)]] namespace between UBOs and storage
        // buffers. Storage buffers keep their unified logical slot; shift any
        // colliding UBO bindings past the storage slots. The same remap is
        // applied in reflection.cpp so the reflected binding matches the MSL
        // physical buffer index.
        auto mslResources = msl->get_shader_resources();
        std::vector<uint32_t> usedBufferIndices;
        for (const auto& sb : mslResources.storage_buffers)
            usedBufferIndices.push_back(get_decoration_or_zero(*msl, sb.id, spv::DecorationBinding));
        for (const auto& ub : mslResources.uniform_buffers)
        {
            uint32_t target = get_decoration_or_zero(*msl, ub.id, spv::DecorationBinding);
            while (std::find(usedBufferIndices.begin(), usedBufferIndices.end(), target) != usedBufferIndices.end())
                ++target;
            usedBufferIndices.push_back(target);
            if (target != get_decoration_or_zero(*msl, ub.id, spv::DecorationBinding))
                msl->set_decoration(ub.id, spv::DecorationBinding, target);
        }
    }

    compiler->set_common_options(spv_options);
    std::string code = compiler->compile();

    if (uniform_block_names &&
        (target.lang == axslc::SHADER_LANG_ESSL || target.lang == axslc::SHADER_LANG_GLSL))
    {
        uniform_block_names->clear();
        for (const auto& resource : compiler->get_shader_resources().uniform_buffers)
        {
            UniformBlockNameOverride item;
            item.binding = static_cast<int32_t>(compiler->get_decoration(resource.id, spv::DecorationBinding));
            item.descriptor_set = static_cast<uint16_t>(compiler->has_decoration(resource.id, spv::DecorationDescriptorSet)
                ? compiler->get_decoration(resource.id, spv::DecorationDescriptorSet) : 0);
            item.name = compiler->get_remapped_declared_block_name(resource.id);
            uniform_block_names->push_back(std::move(item));
        }
    }

    return code;
}

} // namespace axslcc::cross
