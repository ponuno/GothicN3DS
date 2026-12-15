// Renderer backend stub: OpenGothic's graphics/shaders.cpp is excluded from
// the headless host build because it depends on generated GLSL-SPIRV headers
// and the Tempest device. The port renderer replaces this backend later.
#include "graphics/shaders.h"

Shaders* Shaders::instance = nullptr;

Shaders::Shaders() {
	instance = this;
}

Shaders::~Shaders() {
	if (instance == this) instance = nullptr;
}

Shaders& Shaders::inst(bool) {
	static Shaders s;
	return s;
}

const Shaders::Options& Shaders::options() {
	static Options o;
	return o;
}

void Shaders::waitCompiler() {}

bool Shaders::isVsmSupported() { return false; }
bool Shaders::isRtsmSupported() { return false; }
bool Shaders::isLightsTreeSupported() { return false; }
bool Shaders::isGi1Supported() { return false; }
bool Shaders::isGi2Supported() { return false; }

const Tempest::RenderPipeline* Shaders::materialPipeline(const Material&, DrawCommands::Type, PipelineType, bool) const {
	static Tempest::RenderPipeline empty;
	return &empty;
}
