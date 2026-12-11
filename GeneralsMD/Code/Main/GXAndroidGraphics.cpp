// SPDX-License-Identifier: GPL-3.0-or-later
#include "GXAndroidGraphics.h"

#include <SDL3/SDL.h>
#include <cstdlib>
#include <cstring>

#include "WW3D2/dx8wrapper.h"
#include "d3d8gles.h"
#include "gles_thread.h"

static bool configureVirtualBackbuffer(int width, int height)
{
	const char *scale = std::getenv("VANGUARD_ANDROID_RENDER_SCALE");
	const int percent = scale ? SDL_clamp(std::atoi(scale), 50, 100) : 100;
	const int renderWidth = width * percent / 100;
	const int renderHeight = height * percent / 100;
	return d3d8gles_SetVirtualBackbuffer(width, height, renderWidth, renderHeight, percent < 100) != 0;
}

bool GXAndroidUsesVulkan()
{
	const char *renderer = std::getenv("VANGUARD_ANDROID_RENDERER");
	return renderer && std::strcmp(renderer, "vulkan") == 0;
}

bool GXAndroidConfigureGles()
{
	const struct { SDL_GLAttr attribute; int value; } attributes[] = {
		{SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES},
		{SDL_GL_CONTEXT_MAJOR_VERSION, 3}, {SDL_GL_CONTEXT_MINOR_VERSION, 0},
		{SDL_GL_RED_SIZE, 8}, {SDL_GL_GREEN_SIZE, 8},
		{SDL_GL_BLUE_SIZE, 8}, {SDL_GL_ALPHA_SIZE, 8},
		{SDL_GL_DEPTH_SIZE, 24}, {SDL_GL_STENCIL_SIZE, 8},
		{SDL_GL_DOUBLEBUFFER, 1},
	};
	for (const auto &entry : attributes) {
		if (!SDL_GL_SetAttribute(entry.attribute, entry.value))
			return false;
	}
	// This backend owns its EGL context on its render thread.
	setenv("GX_D3D8RING", "0", 1);
	DX8Wrapper::Set_Direct3DCreate8_Override(Direct3DCreate8_GLES, "android-gles", false);
	DX8Wrapper::Set_Android_Virtual_Backbuffer(configureVirtualBackbuffer);
	return true;
}

void GXAndroidShutdownGraphics()
{
	gxrt::stop();
}
