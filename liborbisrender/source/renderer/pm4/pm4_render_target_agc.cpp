#include "pm4_render_target_agc.h"

#include <cstring>

namespace
{
	// sce::Agc::CxRenderTarget::m_regs[i] offsets for render target slot 0 — see
	// agc/registeroffsetdefs.h.
	constexpr uint16_t kCxRenderTargetOffsets[10] = {
		0x0318, 0x031b, 0x031c, 0x031d, 0x031e, 0x031f, 0x0321, 0x0323, 0x0324, 0x0325
	};

	constexpr uint32_t kPm4Type3 = 3;
	constexpr uint32_t kPm4Type2Nop = 0x80000000;
	constexpr uint32_t kOpcodeSetContextReg = 0x69;       // IT_SET_CONTEXT_REG — sceAgcDcbSetCxRegisterDirect
	constexpr uint32_t kOpcodeLoadContextRegIndex = 0x9F; // sceAgcDcbSetCxRegistersIndirect ("index" mode)

	// Accumulates writes to CxRenderTarget's 10 registers (slot 0) as they're seen,
	// regardless of whether they arrive as ten direct writes or one indirect block —
	// mirrors pm4_render_target.cpp's per-slot CB_COLORn_* shadow.
	struct render_target_shadow
	{
		uint32_t regs[10] = {};
		bool     have[10] = {};

		bool complete() const
		{
			for (bool b : have)
				if (!b) return false;
			return true;
		}

		void set(uint32_t offset, uint32_t value)
		{
			for (int i = 0; i < 10; i++)
			{
				if (kCxRenderTargetOffsets[i] == offset)
				{
					regs[i] = value;
					have[i] = true;
					return;
				}
			}
		}

		sce::Agc::CxRenderTarget as_render_target() const
		{
			sce::Agc::CxRenderTarget rt;
			memcpy(&rt, regs, sizeof(regs));
			return rt;
		}
	};

	uint64_t area_of(const sce::Agc::CxRenderTarget& rt)
	{
		sce::Agc::Core::RenderTargetSpec spec;
		if (sce::Agc::Core::translate(&spec, &rt) != SCE_OK)
			return 0;

		return static_cast<uint64_t>(spec.m_width) * static_cast<uint64_t>(spec.m_height);
	}

	void consider(pm4_agc::scan_result& out, const render_target_shadow& shadow)
	{
		if (!shadow.complete())
			return;

		auto rt = shadow.as_render_target();
		auto area = area_of(rt);
		if (area == 0)
			return;

		if (!out.has_largest || area > area_of(out.largest))
		{
			out.largest = rt;
			out.has_largest = true;
		}
	}

	void scan_dcb(const uint32_t* dwords, uint32_t sizeInDwords, pm4_agc::scan_result& out)
	{
		render_target_shadow shadow;

		uint32_t i = 0;
		while (i < sizeInDwords)
		{
			uint32_t header = dwords[i];

			// Type-2 packets are a single-dword NOP/alignment filler (the fixed value
			// 0x80000000, no length field) — skip and keep scanning rather than treating
			// them as unrecognized and aborting.
			if (header == kPm4Type2Nop)
			{
				i += 1;
				continue;
			}

			uint32_t type = header >> 30;
			if (type != kPm4Type3)
			{
				// Not a packet shape this scanner understands (Type-0/1 are legacy and
				// not something Agc emits). Stop rather than risk misinterpreting
				// arbitrary bytes as further packet headers.
				break;
			}

			uint32_t count = ((header >> 16) & 0x3FFF) + 1; // payload dwords following the header
			uint32_t opcode = (header >> 8) & 0xFF;

			if (i + 1 + count > sizeInDwords)
				break; // truncated/malformed — bail out rather than read past the buffer

			if (opcode == kOpcodeSetContextReg && count >= 2)
			{
				uint32_t offset = dwords[i + 1] & 0xFFFF;
				uint32_t value = dwords[i + 2];
				shadow.set(offset, value);
				consider(out, shadow);
			}
			else if (opcode == kOpcodeLoadContextRegIndex && count >= 4)
			{
				uint64_t addr = static_cast<uint64_t>(dwords[i + 1]) | (static_cast<uint64_t>(dwords[i + 2]) << 32);
				uint32_t regCount = dwords[i + 4] & 0x3FFF;

				// addr points at regCount {offset:32, value:32} pairs in plain
				// CPU-readable memory — the packet itself carries only the pointer, not
				// the data (see the file comment in the header for how this was
				// confirmed). Safe to dereference directly; this is memory the CPU
				// already has access to, not something that only exists once the GPU
				// executes the packet.
				if (addr != 0 && regCount > 0 && regCount <= 256)
				{
					auto* pairs = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(addr));
					for (uint32_t p = 0; p < regCount; p++)
						shadow.set(pairs[p * 2 + 0], pairs[p * 2 + 1]);

					consider(out, shadow);
				}
			}

			i += 1 + count;
		}
	}
}

namespace pm4_agc
{
	bool find_render_targets(void* const dcbGpuAddrs[], const uint32_t dcbSizesInDwords[], uint32_t count, scan_result& out)
	{
		out = scan_result{};

		for (uint32_t i = 0; i < count; i++)
		{
			if (!dcbGpuAddrs[i] || dcbSizesInDwords[i] < 1)
				continue;

			scan_dcb(reinterpret_cast<const uint32_t*>(dcbGpuAddrs[i]), dcbSizesInDwords[i], out);
		}

		return out.has_largest;
	}

	bool find_largest_render_target(void* const dcbGpuAddrs[], const uint32_t dcbSizesInDwords[], uint32_t count, sce::Agc::CxRenderTarget& outTarget)
	{
		scan_result result;
		if (!find_render_targets(dcbGpuAddrs, dcbSizesInDwords, count, result))
			return false;

		outTarget = result.largest;
		return true;
	}
}
