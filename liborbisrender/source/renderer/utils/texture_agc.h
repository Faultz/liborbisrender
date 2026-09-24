#pragma once

#include <liborbisutil.h>

#include <string>

#include <agc/core.h>

#include <png_dec.h>
#include <jpeg_dec.h>

// AGC counterpart of texture.h. sce::Agc::Core::Texture (a T#/resource-descriptor
// wrapper, like sce::Gnm::Texture) plays the same role sce::Gnm::Texture does on GNM,
// but surfaces are always allocated+tiled explicitly through AgcGpuAddress rather than
// via GpuAddress::TilingParameters — see decode_png()/create_from_data() for the
// pattern (lifted from the sample's tileSurface() helper in
// sampleutil/graphics/platform_agc/context_agc.cpp).
class texture_agc : public sce::Agc::Core::Texture
{
public:
	texture_agc() : initialized(false) { }
	texture_agc(const std::string& path);

	~texture_agc();

	operator bool() const { return initialized; }

	void register_resource(std::string name);

	bool decode_png(const std::string& file);

	bool create(const std::string& file);
	bool create_from_data(const void* pixels, int width, int height,
		sce::Agc::Core::DataFormat format = { sce::Agc::Core::TypedFormat::k8_8_8_8Srgb, sce::Agc::Core::Swizzle::kRGBA_R4S4 });

	static inline liborbisutil::memory::direct_memory_allocator* allocator;

private:
	bool initialized = false;
	std::string file_path;

	static inline int texture_count = 0;
};
