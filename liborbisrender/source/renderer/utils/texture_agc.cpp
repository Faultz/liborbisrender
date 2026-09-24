#include "texture_agc.h"

namespace
{
	// Ports tileSurface() from the Prospero SDK sample
	// (sampleutil/graphics/platform_agc/context_agc.cpp) — AGC surfaces are always
	// tiled explicitly via AgcGpuAddress, there's no TilingParameters::initFromTexture
	// shortcut like on GNM.
	bool tile_surface(void* tiledData, const void* untiledSurface, const sce::Agc::Core::TextureSpec& spec, uint32_t mipLevel, uint32_t arraySlice)
	{
		sce::AgcGpuAddress::SurfaceDescription desc;
		if (sce::Agc::Core::translate(&desc, &spec) != SCE_OK)
			return false;

		sce::AgcGpuAddress::SurfaceSummary summary;
		if (sce::AgcGpuAddress::computeSurfaceSummary(&summary, &desc) != SCE_OK)
			return false;

		sce::Agc::Core::ElementDimensions elemDim;
		if (sce::Agc::Core::translate(&elemDim, spec.m_format.m_format) != SCE_OK)
			return false;

		uint32_t totalBitsPerElement = (UINT32_C(1) << elemDim.m_bytesPerElementLog2) << 3;
		uint32_t texelsPerElement = elemDim.m_texelsPerElementWide * elemDim.m_texelsPerElementTall;

		sce::Agc::SizeAlign sizeAlign = sce::Agc::Core::getSize(&spec);
		return sce::AgcGpuAddress::tileSurface(
			tiledData, sizeAlign.m_size, untiledSurface,
			spec.getWidth() * spec.getHeight() * (totalBitsPerElement / texelsPerElement) / 8,
			&summary, mipLevel, arraySlice) == SCE_OK;
	}
}

texture_agc::texture_agc(const std::string& path)
{
	create(path);
}

texture_agc::~texture_agc()
{
}

void texture_agc::register_resource(std::string name)
{
#ifdef _DEBUG
	sce::Agc::ResourceRegistration::OwnerHandle owner = sce::Agc::ResourceRegistration::kInvalidOwnerHandle;
	sce::Agc::ResourceRegistration::registerOwner(&owner, "texture_agc");

	sce::Agc::ResourceRegistration::ResourceHandle rh;
	sce::Agc::ResourceRegistration::registerResource(&rh, owner, getDataAddress(), sce::Agc::Core::getSize(this).m_size, name.c_str(), sce::Agc::ResourceRegistration::ResourceType::kTextureBaseAddress, 0);
#endif
}

bool texture_agc::create_from_data(const void* pixels, int width, int height, sce::Agc::Core::DataFormat format)
{
	if (!allocator)
		return false;

	sce::Agc::Core::TextureSpec spec;
	spec.init();
	spec.m_type = sce::Agc::Core::Texture::Type::k2d;
	spec.m_width = width;
	spec.m_height = height;
	spec.m_format = format;
	spec.m_tileMode = sce::Agc::Core::Texture::TileMode::kLinear;

	sce::Agc::SizeAlign sizeAlign = sce::Agc::Core::getSize(&spec);
	void* buffer = allocator->allocate(sizeAlign.m_size, sizeAlign.m_align, liborbisutil::string::format("Texture Allocate %i", texture_count++));
	if (!buffer)
		return false;

	spec.m_dataAddress = buffer;

	if (sce::Agc::Core::initialize(static_cast<sce::Agc::Core::Texture*>(this), &spec) != SCE_OK)
	{
		allocator->free(buffer);
		return false;
	}

	if (!tile_surface(buffer, pixels, spec, 0, 0))
	{
		allocator->free(buffer);
		return false;
	}

	register_resource("texture_agc");

	initialized = true;
	return true;
}

bool texture_agc::decode_png(const std::string& file)
{
	FILE* fp = fopen(file.c_str(), "rb");
	if (!fp)
		return false;

	fseek(fp, 0, SEEK_END);
	long size = ftell(fp);
	fseek(fp, 0, SEEK_SET);

	if (size <= 0)
	{
		fclose(fp);
		return false;
	}

	std::vector<uint8_t> file_data(size);
	fread(file_data.data(), 1, size, fp);
	fclose(fp);

	ScePngDecParseParam parseParam{};
	ScePngDecImageInfo imageInfo{};
	parseParam.pngMemAddr = file_data.data();
	parseParam.pngMemSize = (uint32_t)size;
	if (scePngDecParseHeader(&parseParam, &imageInfo) < 0)
		return false;

	ScePngDecCreateParam createParam{};
	createParam.thisSize = sizeof(createParam);
	createParam.attribute = imageInfo.bitDepth >> 4;
	createParam.maxImageWidth = imageInfo.imageWidth;
	int decSize = scePngDecQueryMemorySize(&createParam);
	if (decSize < 0)
		return false;

	std::vector<uint8_t> decoder_mem(decSize);

	ScePngDecHandle handle;
	if (scePngDecCreate(&createParam, decoder_mem.data(), decSize, &handle) < 0)
		return false;

	std::vector<uint8_t> rgba(imageInfo.imageWidth * imageInfo.imageHeight * 4);

	ScePngDecDecodeParam decodeParam{};
	decodeParam.pngMemAddr = file_data.data();
	decodeParam.pngMemSize = (uint32_t)size;
	decodeParam.imageMemAddr = rgba.data();
	decodeParam.imageMemSize = (uint32_t)rgba.size();
	decodeParam.imagePitch = imageInfo.imageWidth * 4;
	decodeParam.pixelFormat = SCE_PNG_DEC_PIXEL_FORMAT_R8G8B8A8;
	decodeParam.alphaValue = 255;

	bool ok = scePngDecDecode(handle, &decodeParam, nullptr) >= 0;
	scePngDecDelete(handle);

	if (!ok)
		return false;

	file_path = file;
	return create_from_data(rgba.data(), imageInfo.imageWidth, imageInfo.imageHeight);
}

bool texture_agc::create(const std::string& file)
{
	return decode_png(file);
}
