#include "render_context_base.h"

#include <kernel.h>
#include <sys/dmem.h>

bool render_context_base::create_allocators(size_t garlic_size, size_t onion_size)
{
#if _SCE_TARGET_OS_ORBIS
	const SceKernelMemoryType garlic_type = SCE_KERNEL_WC_GARLIC;
	const SceKernelMemoryType onion_type = SCE_KERNEL_WB_ONION;
#elif _SCE_TARGET_OS_PROSPERO
	const SceKernelMemoryType garlic_type = SCE_KERNEL_MTYPE_C;
	const SceKernelMemoryType onion_type = SCE_KERNEL_MTYPE_C_SHARED;
#endif

	garlic_memory_allocator = new liborbisutil::memory::direct_memory_allocator(garlic_size, garlic_type, "render context garlic", SCE_KERNEL_MAIN_DMEM_SIZE + 500_MB);
	if (!garlic_memory_allocator->initialised)
	{
		auto buffer = liborbisutil::resolve::get_module_address<off_t*>("direct-memory-plugin.sprx", "garlic_address");
		if (buffer)
		{
			garlic_memory_allocator = new liborbisutil::memory::direct_memory_allocator(reinterpret_cast<void*>(*buffer), garlic_size, garlic_type, "render context garlic");
			if (garlic_memory_allocator->initialised)
			{
				LOG_DEBUG("using existing garlic allocator from address\n");
			}
		}

		if (!garlic_memory_allocator->initialised)
			return false;
	}

	onion_memory_allocator = new liborbisutil::memory::direct_memory_allocator(onion_size, onion_type, "render context onion", SCE_KERNEL_MAIN_DMEM_SIZE + 500_MB);
	if (!onion_memory_allocator->initialised)
	{
		auto buffer = liborbisutil::resolve::get_module_address<off_t*>("direct-memory-plugin.sprx", "onion_address");
		if (buffer)
		{
			onion_memory_allocator = new liborbisutil::memory::direct_memory_allocator(reinterpret_cast<void*>(*buffer), onion_size, onion_type, "render context onion");
			if (onion_memory_allocator->initialised)
			{
				LOG_DEBUG("using existing onion allocator from address\n");
			}
		}

		if (!onion_memory_allocator->initialised)
			return false;
	}

	return true;
}

void render_context_base::release_allocators()
{
	if (garlic_memory_allocator)
	{
		delete garlic_memory_allocator;
		garlic_memory_allocator = nullptr;
		LOG_DEBUG("garlic memory allocator released\n");
	}

	if (onion_memory_allocator)
	{
		delete onion_memory_allocator;
		onion_memory_allocator = nullptr;
		LOG_DEBUG("onion memory allocator released\n");
	}
}
