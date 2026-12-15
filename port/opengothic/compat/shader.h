// Port-side replacement for the generated OpenGothic shader table header.
// OpenGothic's common/graphics/shaders.cpp is compiled unmodified against this
// header; the port renderer does not use SPIR-V bytecode, so accessors return
// an empty shader blob and the Tempest adapter creates a CPU pipeline handle.
#pragma once

#include <cstddef>
#include <string_view>

struct GothicShader {
	const char* data = nullptr;
	size_t len = 0;

	static GothicShader get(std::string_view) { return GothicShader {}; }
};
