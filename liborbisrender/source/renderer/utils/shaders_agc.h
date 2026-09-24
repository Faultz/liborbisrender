#pragma once

#include <liborbisutil.h>

#include <string>

#include <agc.h>

// AGC counterpart of shaders.h — but not a line-for-line port, because the two shader
// models don't actually correspond:
//
//   - shaders.h's shader_program is a runtime loader: it parses a .sb binary blob
//     (sce::Gnmx::parseShader), copies the shader code/header into GPU memory, builds a
//     resource offset table, and offers by-name constant-buffer lookup
//     (get_constant_buffer_slot("name")) because the reflection data needed for that
//     lookup only exists once the binary has been parsed.
//   - Agc shaders are compiled offline and linked directly into the binary as
//     `extern const sce::Agc::Shader` objects (via the [CxxSymbol("Shader::name")]
//     attribute on the shader's entry point — see imgui_vv.pssl/imgui_p.pssl and the
//     note in imgui_impl_prospero.h). There is no runtime load step, no allocator, and
//     no by-name reflection query — SRT (shader resource table) data is bound
//     positionally as a plain C++ struct pointer (see Frame::ImguiSrtData in
//     imgui_srt_common.h), not looked up by name.
//
// So shader_program_agc is a thin wrapper around the two/three already-linked Shader
// pointers plus the render-state boilerplate every AGC draw needs (interpolant mapping,
// primitive state, Cx/Sh register upload) — see bind(). SRT data binding is exposed as
// a template (bind_srt_data()) instead of set_uniform_data(name, ...), since there's no
// name to look up by; the caller already knows its SRT struct's layout at compile time.
namespace agc_shader
{
	// Every Cx/Sh/Uc register struct is a fixed-size array of register dwords under the
	// hood (see the Prospero SDK's imgui_impl_agc.cpp sample), so setting one means
	// looping set*RegisterDirect() over its elements. Shared here instead of being
	// duplicated per call site (imgui_impl_agc.cpp used to keep its own copies).
	template<class T>
	void set_cx_registers(sce::Agc::DrawCommandBuffer* dcb, T& regs)
	{
		for (uint32_t i = 0; i < sizeof(T) / sizeof(sce::Agc::CxRegister); i++)
			dcb->setCxRegisterDirect(((sce::Agc::CxRegister*)&regs)[i]);
	}
	template<class T>
	void set_sh_registers(sce::Agc::DrawCommandBuffer* dcb, T& regs)
	{
		for (uint32_t i = 0; i < sizeof(T) / sizeof(sce::Agc::ShRegister); i++)
			dcb->setShRegisterDirect(((sce::Agc::ShRegister*)&regs)[i]);
	}
	template<class T>
	void set_uc_registers(sce::Agc::DrawCommandBuffer* dcb, T& regs)
	{
		for (uint32_t i = 0; i < sizeof(T) / sizeof(sce::Agc::UcRegister); i++)
			dcb->setUcRegisterDirect(((sce::Agc::UcRegister*)&regs)[i]);
	}
}

class shader_program_agc
{
public:
	shader_program_agc() = default;
	shader_program_agc(const std::string& name, const sce::Agc::Shader* vertexShader, const sce::Agc::Shader* pixelShader)
		: name(name), vertex_shader(vertexShader), pixel_shader(pixelShader)
	{
	}

	// Sets up interpolant mapping/primitive state and uploads both shaders' Cx/Sh
	// registers — the render-state part of what shaders.h's bind() does, minus the
	// setVsShader()/setPsShader() call, which doesn't exist on Agc: the registers
	// themselves carry the binding once uploaded.
	void bind(sce::Agc::DrawCommandBuffer* dcb, sce::Agc::UcPrimitiveType::Type primType = sce::Agc::UcPrimitiveType::Type::kTriList) const
	{
		sce::Agc::CxShaderLinkage cxLinkage;
		sce::Agc::UcPrimitiveState ucLinkage;
		sce::Agc::createInterpolantMapping(&cxLinkage.m_interpolantMapping, vertex_shader, pixel_shader);
		sce::Agc::createPrimState(&cxLinkage.m_primState, &ucLinkage, nullptr, vertex_shader, primType);
		agc_shader::set_cx_registers(dcb, cxLinkage);
		agc_shader::set_uc_registers(dcb, ucLinkage);

		dcb->setCxRegistersIndirect(vertex_shader->m_cxRegisters, vertex_shader->m_numCxRegisters);
		dcb->setShRegistersIndirect(vertex_shader->m_shRegisters, vertex_shader->m_numShRegisters);
		dcb->setCxRegistersIndirect(pixel_shader->m_cxRegisters, pixel_shader->m_numCxRegisters);
		dcb->setShRegistersIndirect(pixel_shader->m_shRegisters, pixel_shader->m_numShRegisters);
	}

	// Binds an SRT struct to both stages at once — pass the same pointer to both if the
	// vs/ps shaders share one SRT layout (as the ImGui shaders do; see
	// Frame::ImguiSrtData), or call per-stage below if they don't.
	template<typename SrtT>
	void bind_srt_data(sce::Agc::DrawCommandBuffer* dcb, SrtT* data) const
	{
		bind_vs_srt_data(dcb, data);
		bind_ps_srt_data(dcb, data);
	}

	template<typename SrtT>
	void bind_vs_srt_data(sce::Agc::DrawCommandBuffer* dcb, SrtT* data) const
	{
		auto range = sce::Agc::Core::getResourceUserDataRange(vertex_shader, sce::Agc::UserDataLayout::DirectResourceType::kShaderResourceTable);
		sce::Agc::bindUserData(nullptr, dcb, vertex_shader->m_type, range.m_start, data, range.size());
	}

	template<typename SrtT>
	void bind_ps_srt_data(sce::Agc::DrawCommandBuffer* dcb, SrtT* data) const
	{
		auto range = sce::Agc::Core::getResourceUserDataRange(pixel_shader, sce::Agc::UserDataLayout::DirectResourceType::kShaderResourceTable);
		sce::Agc::bindUserData(nullptr, dcb, pixel_shader->m_type, range.m_start, data, range.size());
	}

	const sce::Agc::Shader* get_vertex_shader() const { return vertex_shader; }
	const sce::Agc::Shader* get_pixel_shader() const { return pixel_shader; }

	std::string name;

private:
	const sce::Agc::Shader* vertex_shader = nullptr;
	const sce::Agc::Shader* pixel_shader = nullptr;
};
