// Port-side replacement for the generated OpenGothic shader table header.
// OpenGothic's common/graphics/shaders.cpp is compiled unmodified against this
// header.  The port renderer does not load SPIR-V bytecode; instead the shader
// name itself is passed through the Tempest::Shader handle so the CPU adapter
// can identify which OpenGothic pipeline is bound and execute its equivalent
// rasterization path against our gfx_soft/PICA renderer.
#pragma once

#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>

struct GothicShader {
	const char* data = nullptr;
	size_t len = 0;

	static GothicShader get(std::string_view name) {
		static std::mutex mtx;
		static std::unordered_set<std::string> pool;
		std::lock_guard<std::mutex> lk(mtx);
		auto it = pool.emplace(name).first;
		return GothicShader{it->data(), it->size()};
	}
};
