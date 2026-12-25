/*=============================================================================
	CheckExtensions.cpp: Check if extensions are available.
	Copyright 2014-2017 Oldunreal

	Revision history:
		* Created by Smirftsch
=============================================================================*/

// Include GLM
#include <glm/glm.hpp>
#if XOPENGL_TRANSCODE
#include "astcenc.h"
unsigned int XOpenGLASTCThreads(); // ASTCEncoder.cpp
#endif
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include "XOpenGLDrv.h"
#include "XOpenGL.h"


#ifdef __EMSCRIPTEN__
// Exact-token search of AllExtensions, which CreateOpenGLContext builds with a space after every name;
// the leading space keeps "EXT_sRGB" from matching inside "GL_EXT_sRGB".
static UBOOL XOpenGLHasExtension(const FString& AllExtensions, const FString& Name)
{
	const FString Haystack = FString(TEXT(" ")) + AllExtensions;
	const FString Needle = FString(TEXT(" ")) + Name + FString(TEXT(" "));
	return Haystack.InStr(*Needle) != -1;
}
#endif

UBOOL UXOpenGLRenderDevice::GLExtensionSupported(FString ExtensionName)
{
#ifdef __EMSCRIPTEN__
	// On the web the WebGL context is not SDL's, so the context's own extension list is searched. WebGL
	// names extensions without the "GL_" prefix (WEBGL_compressed_texture_s3tc,
	// EXT_texture_filter_anisotropic), so a "GL_" name is retried without it.
	if (XOpenGLHasExtension(AllExtensions, ExtensionName))
		return TRUE;
	if (ExtensionName.Left(3) == FString(TEXT("GL_")))
		return XOpenGLHasExtension(AllExtensions, ExtensionName.Mid(3));
	return FALSE;
#elif SDLBUILD
    return SDL_GL_ExtensionSupported(appToAnsi(*ExtensionName));
#else
    return AllExtensions.InStr(*FString::Printf(TEXT("%s "), *ExtensionName)) != -1;
#endif
}

void UXOpenGLRenderDevice::CheckExtensions()
{
	guard(UXOpenGLRenderDevice::CheckExtensions);

#ifdef __LINUX_ARM__
    if (GenerateMipMaps)
    {
        if (GLExtensionSupported(TEXT("GL_EXT_texture_storage"))  && GenerateMipMaps)
        {
            if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_EXT_texture_storage found. GenerateMipMaps enabled."));
        }
        else
        {
            GWarn->Logf(TEXT("XOpenGL: GL_EXT_texture_storage not found. GenerateMipMaps disabled."));
            GenerateMipMaps = false;
        }
    }

    if (UseBindlessTextures)
    {
        if (GLExtensionSupported(TEXT("GL_IMG_bindless_texture")))
        {
            if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_IMG_bindless_texture found. UseBindlessTextures enabled."));
        }
        else
        {
            GWarn->Logf(TEXT("XOpenGL: GL_IMG_bindless_texture not found. UseBindlessTextures disabled"));
            UseBindlessTextures = false;
        }
    }
	//usually we would assume this extension to be supported in general, but it seems not every driver really does in ES mode. (RasPi, AMD Radeon R5 Graphics, ???)
    if (GLExtensionSupported(TEXT("GL_EXT_clip_cull_distance")) || GLExtensionSupported(TEXT("GL_ARB_cull_distance")))
    {
        if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_ARB_cull_distance / GL_EXT_clip_cull_distance found."));
        if (IsES())
        {
            // GLSL ES forbids redeclaring gl_ClipDistance, and a program that writes the extension's own sized
            // array does not link on the Qualcomm driver: an ES profile draws without clip planes, as WebGL does.
            GWarn->Logf(TEXT("XOpenGL: ES profile: clip planes off (gl_ClipDistance programs do not link)."));
            SupportsClipDistance = false;
        }
    }
    else
    {
        GWarn->Logf(TEXT("XOpenGL: GL_ARB_cull_distance / GL_EXT_clip_cull_distance not found."));
        SupportsClipDistance = false; // have to disable this functionality.
    }

    SupportsNVIDIAMemoryInfo = false; // found no such info available...yet?
    SupportsAMDMemoryInfo = false;
#else
    if (UsePersistentBuffers)
    {
        if (GLExtensionSupported(TEXT("GL_ARB_buffer_storage")))
        {
            if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_ARB_buffer_storage found. UsePersistentBuffers enabled."));
        }
        else
        {
            GWarn->Logf(TEXT("XOpenGL: GL_ARB_buffer_storage not found. UsePersistentBuffers disabled."));
            UsePersistentBuffers = false;
        }
    }

#if SDLBUILD && !defined(__EMSCRIPTEN__)
	// Lets the driver build the shaders on as many threads as it likes; a browser does so on its own.
	if (GLExtensionSupported(TEXT("GL_KHR_parallel_shader_compile")) || GLExtensionSupported(TEXT("GL_ARB_parallel_shader_compile")))
	{
		typedef void (APIENTRYP PFNMAXSHADERCOMPILERTHREADS)(GLuint Count);
		auto MaxShaderCompilerThreads = (PFNMAXSHADERCOMPILERTHREADS)SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsKHR");
		if (!MaxShaderCompilerThreads)
			MaxShaderCompilerThreads = (PFNMAXSHADERCOMPILERTHREADS)SDL_GL_GetProcAddress("glMaxShaderCompilerThreadsARB");
		if (MaxShaderCompilerThreads)
			MaxShaderCompilerThreads(0xFFFFFFFFu);
	}
#endif

    if (UseBufferInvalidation)
    {
        if (GLExtensionSupported(TEXT("GL_ARB_invalidate_subdata")))
        {
            if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_ARB_invalidate_subdata found. UseBufferInvalidation enabled."));
        }
        else
        {
            GWarn->Logf(TEXT("XOpenGL: GL_ARB_invalidate_subdata not found. UseBufferInvalidation disabled."));
            UseBufferInvalidation = false;
        }
    }

    if (GenerateMipMaps)
    {
        if (GLExtensionSupported(TEXT("GL_ARB_texture_storage")))
        {
            if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_ARB_texture_storage found. GenerateMipMaps enabled."));
        }
        else
        {
            GWarn->Logf(TEXT("XOpenGL: GL_ARB_texture_storage not found. GenerateMipMaps disabled."));
            GenerateMipMaps = false;
        }
    }

    if (UseBindlessTextures)
    {
		if (GLExtensionSupported(TEXT("GL_ARB_bindless_texture")))
        {
            if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_ARB_bindless_texture found. UseBindlessTextures enabled."));
        }
        else
        {
            GWarn->Logf(TEXT("XOpenGL: GL_ARB_bindless_texture not found. UseBindlessTextures disabled."));
            UseBindlessTextures = false;
        }
    }

    if (GLExtensionSupported(TEXT("GL_ARB_shader_storage_buffer_object")))
    {
        SupportsSSBO = true;
    }    

	if (GLExtensionSupported(TEXT("GL_ARB_gpu_shader_int64")))
	{
        SupportsGLSLInt64 = true;
	}

    //usually we would assume this extension to be supported in general, but it seems not every driver really does in ES mode. (RasPi, AMD Radeon R5 Graphics, ???)
    if (GLExtensionSupported(TEXT("GL_EXT_clip_cull_distance")) || GLExtensionSupported(TEXT("GL_ARB_cull_distance")))
    {
        if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_ARB_cull_distance / GL_EXT_clip_cull_distance found."));
        if (IsES())
        {
            // GLSL ES forbids redeclaring gl_ClipDistance, and a program that writes the extension's own sized
            // array does not link on the Qualcomm driver: an ES profile draws without clip planes, as WebGL does.
            GWarn->Logf(TEXT("XOpenGL: ES profile: clip planes off (gl_ClipDistance programs do not link)."));
            SupportsClipDistance = false;
        }
    }
    else
    {
        GWarn->Logf(TEXT("XOpenGL: GL_ARB_cull_distance / GL_EXT_clip_cull_distance not found."));
        SupportsClipDistance = false; // have to disable this functionality.
    }

    if (GLExtensionSupported(TEXT("GL_NVX_gpu_memory_info")))
    {
        if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_NVX_gpu_memory_info found."));
        SupportsNVIDIAMemoryInfo = true;
    }
    else SupportsNVIDIAMemoryInfo = false;

    if (GLExtensionSupported(TEXT("GL_ATI_meminfo")))
    {
        if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_ATI_meminfo found."));
        SupportsAMDMemoryInfo = true;
    }
    else SupportsAMDMemoryInfo = false;

    if (UseShaderDrawParameters)
    {
        if (GLExtensionSupported(TEXT("GL_ARB_shader_draw_parameters")) && SupportsSSBO)
        {
            if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_ARB_shader_draw_parameters and GL_ARB_shader_storage_buffer_object found. UseShaderDrawParameters enabled."));
        }
        else
        {
            GWarn->Logf(TEXT("XOpenGL: GL_ARB_shader_draw_parameters or GL_ARB_shader_storage_buffer_object not found. UseShaderDrawParameters disabled."));
            UseShaderDrawParameters = false;
        }

        glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &MaxSSBOBlockSize);
    }

#if !SDLBUILD // not worth the hassle with GLX, let SDL check if it works for now.
    if (GLExtensionSupported(TEXT("WGL_EXT_swap_control")))
    {
        if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: WGL_EXT_swap_control found."));
        SupportsSwapControl = true;
    }
    else
    {
        GWarn->Logf(TEXT("XOpenGL: WGL_EXT_swap_control not found. Can't set VSync options."));
        SupportsSwapControl = false;
    }

    if (GLExtensionSupported(TEXT("WGL_EXT_swap_control_tear")))
    {
        if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: WGL_EXT_swap_control_tear found."));
        SupportsSwapControlTear = true;
    }
    else
    {
        GWarn->Logf(TEXT("WGL_EXT_swap_control_tear is not supported by device."));
        SupportsSwapControlTear = false;
    }
# else
    // Just some additional info to check on...
    INT r=0, g=0, b=0, a=0, db=0, srgb=0, dbu=0;
    SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &r);
    SDL_GL_GetAttribute(SDL_GL_GREEN_SIZE, &g);
    SDL_GL_GetAttribute(SDL_GL_BLUE_SIZE, &b);
    SDL_GL_GetAttribute(SDL_GL_ALPHA_SIZE, &a);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: SDL_GL RED_SIZE:%i GREEN_SIZE:%i BLUE_SIZE:%i ALPHA_SIZE:%i"),r,g,b,a);

    SDL_GL_GetAttribute(SDL_GL_DEPTH_SIZE, &db);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: SDL_GL_DEPTH_SIZE DesiredDepthBits: %i, provided: %i"),DesiredDepthBits, db);

    if (UseSRGBTextures)
    {
        SDL_GL_GetAttribute(SDL_GL_FRAMEBUFFER_SRGB_CAPABLE, &srgb);
        if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: SDL_GL_FRAMEBUFFER_SRGB_CAPABLE: %i"),srgb);
    }
# endif

    INT MaxTextureImageUnits = 0;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &MaxTextureImageUnits);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxTextureImageUnits: %i"), MaxTextureImageUnits);

    INT MaxVertexTextureImageUnits = 0;
    glGetIntegerv(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS, &MaxVertexTextureImageUnits);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxVertexTextureImageUnits: %i"), MaxVertexTextureImageUnits);

    INT MaxImageUnits = 0;
    glGetIntegerv(GL_MAX_IMAGE_UNITS, &MaxImageUnits);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxImageUnits: %i"), MaxImageUnits);
#endif

    if (GLExtensionSupported(TEXT("GL_KHR_debug")) && UseOpenGLDebug)
    {
        GWarn->Logf(TEXT("XOpenGL: OpenGL debugging extension found!"));
    }
    else if (UseOpenGLDebug)
    {
        GWarn->Logf(TEXT("XOpenGL: OpenGL debugging extension not found! Disabling UseOpenGLDebug"));
        UseOpenGLDebug = 0;
    }

	INT MaxCombinedTextureImageUnits = 0;
	glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &MaxCombinedTextureImageUnits);
	if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxCombinedTextureImageUnits: %i"), MaxCombinedTextureImageUnits);

	INT MaxElementsVertices = 0;
	glGetIntegerv(GL_MAX_ELEMENTS_VERTICES, &MaxElementsVertices);
	if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxElementsVertices: %i"), MaxElementsVertices);

	INT MaxUniformBufferBindings = 0;
	glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &MaxUniformBufferBindings);
	if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxUniformBufferBindings: %i"), MaxUniformBufferBindings);

	if (OpenGLVersion == GL_Core)
	{
		INT MaxDualSourceDrawBuffers;
		glGetIntegerv(GL_MAX_DUAL_SOURCE_DRAW_BUFFERS, &MaxDualSourceDrawBuffers);
		if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxDualSourceDrawBuffers: %i"), MaxDualSourceDrawBuffers);
	}

	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &MaxTextureSize);
	if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxTextureSize: %i"), MaxTextureSize);

	if (!GLExtensionSupported(TEXT("GL_EXT_texture_lod_bias")))
	{
		GWarn->Logf(TEXT("XOpenGL: Texture lod bias extension not found!"));
		LODBias = 0;
	}

    if (!GLExtensionSupported(TEXT("GL_EXT_texture_compression_s3tc"))
#if XOGL_UE1_V4XX
        // WebGL exposes S3TC as WEBGL_compressed_texture_s3tc. The DXT format tokens are the same, and
        // Emscripten enables every extension it reports, so the compressed upload path works unchanged.
        && !GLExtensionSupported(TEXT("WEBGL_compressed_texture_s3tc"))
        && !GLExtensionSupported(TEXT("GL_WEBGL_compressed_texture_s3tc"))
#endif
        )
	{
		GWarn->Logf(TEXT("XOpenGL: GL_EXT_texture_compression_s3tc extension not found!"));
        SupportsS3TC = false;
	}
#if XOPENGL_TRANSCODE
    // Without S3TC, DXT1 mips are transcoded at upload: to ASTC 4x4 (astcenc; 8 bits a texel, near lossless from
    // DXT1) where the context has ASTC, else to ETC2 RGB (etcpak; 4 bits a texel). With neither, the engine keeps
    // the P8 mips. The choice follows the context's formats only, on every platform.
    DXT1Transcode = DXT1_None;
    if (!SupportsS3TC)
    {
        const bool ASTC = GLExtensionSupported(TEXT("GL_KHR_texture_compression_astc_ldr"))
            || GLExtensionSupported(TEXT("WEBGL_compressed_texture_astc"))
            || GLExtensionSupported(TEXT("GL_WEBGL_compressed_texture_astc"));
        // ETC2: core in OpenGL ES 3.0 and in desktop GL with ARB_ES3_compatibility; WebGL names it as an extension.
#ifdef __EMSCRIPTEN__
        const bool ETC2 = GLExtensionSupported(TEXT("WEBGL_compressed_texture_etc"))
            || GLExtensionSupported(TEXT("GL_WEBGL_compressed_texture_etc"));
#else
        const bool ETC2 = IsES() || GLExtensionSupported(TEXT("GL_ARB_ES3_compatibility"));
#endif
        if (ASTC && !ASTCContext)
        {
            astcenc_config Config;
            if (astcenc_config_init(ASTCENC_PRF_LDR, 4, 4, 1, ASTCENC_PRE_FASTEST, 0, &Config) != ASTCENC_SUCCESS
                || astcenc_context_alloc(&Config, XOpenGLASTCThreads(), &ASTCContext, NULL) != ASTCENC_SUCCESS)
            {
                GWarn->Logf(TEXT("XOpenGL: the ASTC encoder did not start"));
                ASTCContext = NULL;
            }
        }
        SupportsASTCDecodeMode = GLExtensionSupported(TEXT("GL_EXT_texture_compression_astc_decode_mode"));
        if (ASTC && ASTCContext)
            DXT1Transcode = DXT1_ASTC4x4;
        else if (ETC2)
            DXT1Transcode = DXT1_ETC2;
        debugf(NAME_Init, TEXT("XOpenGL: no S3TC: DXT1 textures %s"),
            DXT1Transcode == DXT1_ASTC4x4 ? TEXT("are transcoded to ASTC 4x4")
            : DXT1Transcode == DXT1_ETC2 ? TEXT("are transcoded to ETC2") : TEXT("use their P8 mips (no ASTC or ETC2)"));
    }
#endif
    // The engine hands a device compressed mips only when it says it takes them: with neither S3TC nor a
    // transcode it gets the P8 ones.
    SupportsTC = SupportsS3TC || DXT1Transcode != DXT1_None;

    if (UseSRGBTextures && !GLExtensionSupported(TEXT("GL_EXT_texture_sRGB")) && !GLExtensionSupported(TEXT("GL_EXT_sRGB"))) //GL_EXT_sRGB for ES
	{
		GWarn->Logf(TEXT("XOpenGL: GL_EXT_texture_sRGB extension not found, UseSRGBTextures disabled!"));
		UseSRGBTextures = 0;
	}

    if (!GLExtensionSupported(TEXT("GL_EXT_texture_filter_anisotropic")))
	{
		GWarn->Logf(TEXT("XOpenGL: Anisotropic filter extension not found!"));
		MaxAnisotropy = 0.f;
	}

	if (MaxAnisotropy > 0.f)
	{
		FLOAT tmp;
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &tmp);
		tmp = Max<FLOAT>(0.f, tmp); // seems in Linux ARM with ODROID-XU4 the extension check fails. Better safe than sorry.

		if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxAnisotropy = (%f/%f)"), MaxAnisotropy, tmp);

        MaxAnisotropy = Min<FLOAT>(MaxAnisotropy, tmp);
		UseTrilinear = true; // Anisotropic filtering doesn't make much sense without trilinear filtering
	}

	if (UseAA)
	{
        if (NumAASamples < 2)
        {
            debugf(TEXT("XOpenGL: NumAASamples was set < 2 but UseAA enabled, increasing to minimum value of 2"));
            NumAASamples = 2;
        }

        INT MaxAASamples = 0;
        glGetIntegerv(GL_MAX_SAMPLES, &MaxAASamples);
        if (NumAASamples>MaxAASamples)
        {
            debugf(TEXT("XOpenGL: NumAASamples was set > maximum samples supported, setting to %i"),MaxAASamples);
			NumAASamples = MaxAASamples;
        }

		INT NumberOfAASamples = 0;
#if SDLBUILD
        INT AABuffers = 0;
        SDL_GL_GetAttribute( SDL_GL_MULTISAMPLEBUFFERS, &AABuffers );
        SDL_GL_GetAttribute( SDL_GL_MULTISAMPLESAMPLES, &NumberOfAASamples );
        if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: SDL_GL_MULTISAMPLEBUFFERS: %i, requested NumAASamples: %i, provided NumAASamples/MaxSamples: (%i/%i)"), AABuffers, NumAASamples, NumberOfAASamples, MaxAASamples);
#else
        glGetIntegerv(GL_MAX_SAMPLES, &MaxAASamples);
		glGetIntegerv(GL_SAMPLES, &NumberOfAASamples);
		if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: NumAASamples: (%i/%i)"), NumberOfAASamples, MaxAASamples);
#endif
	}

	if (GenerateMipMaps && !UsePrecache)
	{
		if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: Enabling UsePrecache for GenerateMipMaps."));
		UsePrecache = 1;
	}

    // Extensions
    NumberOfExtensions = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &NumberOfExtensions);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_NUM_EXTENSIONS found: %i"), NumberOfExtensions);

    // Clipping Planes
    MaxClippingPlanes = 0;
    glGetIntegerv(GL_MAX_CLIP_DISTANCES, &MaxClippingPlanes);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: GL_MAX_CLIP_DISTANCES found: %i"), MaxClippingPlanes);

    MaxUniformBlockSize = 0;
    glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &MaxUniformBlockSize);
    // Some AMD/Mesa drivers report an out-of-range GL_MAX_UNIFORM_BLOCK_SIZE (GL guarantees at least
    // 16384). GetMaximumUniformBufferSize divides by it to size the per-draw buffer, so an implausible
    // value is clamped to 65536.
    if (MaxUniformBlockSize < 16384 || MaxUniformBlockSize > (16 * 1024 * 1024))
    {
        debugf(NAME_Warning, TEXT("XOpenGL: driver reported bogus GL_MAX_UNIFORM_BLOCK_SIZE %i; clamping to 65536 (AMD/Mesa driver bug)"), MaxUniformBlockSize);
        MaxUniformBlockSize = 65536;
    }
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxUniformBlockSize: %i"), MaxUniformBlockSize);
    // LightInfo is six std140 vec4 arrays of LightSlots entries; a GPU at the ES 3 minimum (16 KB) fits 170 lights.
    LightSlots = Clamp<INT>(MaxUniformBlockSize / (6 * 16), 1, MAX_LIGHTS);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: LightSlots: %i"), LightSlots);

    INT MaxOutputComponents = 0;
    glGetIntegerv(GL_MAX_VERTEX_OUTPUT_COMPONENTS, &MaxOutputComponents);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxVertexOutputComponents: %i"), MaxOutputComponents);

    INT MaxVaryingComponents = 0;
    glGetIntegerv(GL_MAX_VARYING_COMPONENTS, &MaxVaryingComponents);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxVaryingComponents: %i"), MaxVaryingComponents);

    INT MaxVaryingVectors = 0;
    glGetIntegerv(GL_MAX_VARYING_VECTORS, &MaxVaryingVectors);
    if (LogDeviceInfo()) debugf(NAME_DevGraphics, TEXT("XOpenGL: MaxVaryingVectors: %i"), MaxVaryingVectors);

	CHECK_GL_ERROR();

	unguard;
}
