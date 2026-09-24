#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <kernel.h>

#ifdef __ORBIS__
#include <gnm.h>
#include <gnmx.h>
#else
#include <agc.h>
#endif

#include <liborbisutil.h>

#ifdef __ORBIS__
#include "../source/renderer/imgui/backend/imgui_impl_orbis.h"
#include "../source/renderer/imgui/backend/imgui_impl_gnm.h"

#include "../source/renderer/utils/texture.h"
#include "../source/renderer/utils/shaders.h"
#include "../source/renderer/render_context.h"
#else
#include "../source/renderer/imgui/backend/imgui_impl_prospero.h"
#include "../source/renderer/imgui/backend/imgui_impl_agc.h"

#include "../source/renderer/utils/texture_agc.h"
#include "../source/renderer/utils/shaders_agc.h"
#include "../source/renderer/render_context_agc.h"
#endif

#pragma comment(lib, "libScePngDec_stub_weak.a")
#pragma comment(lib, "libSceJpegDec_stub_weak.a")
#ifdef __ORBIS__
#pragma comment(lib, "libSceShaderBinary.a")
#endif
#pragma comment(lib, "liborbisutil.a")