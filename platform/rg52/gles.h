#pragma once
#include <GLES3/gl3.h>
#include <cstdint>
namespace g3::gfx::gpu {
void present(int width,int height);
void readFrame();
}
