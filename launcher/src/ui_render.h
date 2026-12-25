// RmlUi's SDL GPU renderer, plus the pictures the screens use, drawn here instead of shipped as files: an image source
// that contains "gen:" names one (see ui_render.cpp for the list). The SDL GPU renderer draws no gradients, so the
// soft backgrounds and the clock rings are textures.
#pragma once
#include "RmlUi_Renderer_SDL_GPU.h"
#include <string>

class UiRender : public RenderInterface_SDL_GPU {
public:
	using RenderInterface_SDL_GPU::RenderInterface_SDL_GPU;
	static inline std::string ui;      // the folder of launcher.rml: a game's launcher_art.h may read files there
	Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) override;
};
