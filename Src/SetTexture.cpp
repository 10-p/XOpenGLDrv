/*=============================================================================
	SetTexture.cpp: Unreal XOpenGL Texture handling.

	Copyright 2014-2021 Oldunreal

	Revision history:
		* Created by Smirftsch
=============================================================================*/

// Include GLM
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include "XOpenGLDrv.h"
#include "XOpenGL.h"

//
// stijn: Drawing a P8 texture as PF_Masked means rendering all pixels with palette index 0 as fully transparent.
// The only way to do this is to fix up these textures just before we upload them. Specifically, we can set
// alpha to 0 on all pixels that index slot 0 in the palette.
//
// The problem is that we might render the textures without PF_Masked later. Without PF_Masked, we need to actually
// pixels that index Palette[0], so we cannot set alpha to 0 on said pixels.
//
// This means we potentially need two copies of all P8 textures: one suitable for masked drawing, with all alpha values
// for Palette[0] pixels set to zero, and one suitable for non-masked drawing with all Palette[0] pixels converted
// to RGBA as-is.
//
// This function ensures the masked and non-masked copies of the texture map to different keys in the BindMap.
// We rely on the fact that the least significant bits of a CacheID are always zero. This means it is safe to reuse
// said bits as a tag (MASKED_TEXTURE_TAG, see XOpenGL.h).
//
// PF_NoSmooth is a draw's flag, not the texture's, and applies to the diffuse texture only (not to the lightmap,
// detail or other layers drawn with it): the draw takes the texture's NoSmoothSampler.
static inline UBOOL DrawsNoSmooth(INT Multi, DWORD PolyFlags)
{
	return Multi == 0 && (PolyFlags & PF_NoSmooth);
}

static void FixCacheID(FTextureInfo& Info, DWORD PolyFlags)
{
	// Only a P8 texture has a masked copy: other kinds (CID_ShadowMap, CID_RenderFogMap) have the tag's bit in their base ID.
	if (Info.Format != TEXF_P8)
		return;
	if (PolyFlags & PF_Masked)
		Info.CacheID |= MASKED_TEXTURE_TAG;
	else
		Info.CacheID &= ~static_cast<QWORD>(MASKED_TEXTURE_TAG);
}

UXOpenGLRenderDevice::FCachedTexture*
UXOpenGLRenderDevice::GetCachedTextureInfo
(
	INT Multi,
	FTextureInfo& Info,
	DWORD PolyFlags,
	BOOL& IsResidentBindlessTexture,
	BOOL& IsBoundToTMU,
	BOOL& IsTextureDataStale,
	BOOL ShouldResetStaleState
)
{
	FixCacheID(Info, PolyFlags);
	FCachedTexture* Result = BindMap->Find(Info.CacheID);
	const UBOOL NoSmooth = DrawsNoSmooth(Multi, PolyFlags);

	if (UsingBindlessTextures && Result && (NoSmooth ? Result->NoSmoothBindlessTexHandle : Result->BindlessTexHandle))
		IsResidentBindlessTexture = TRUE;

	// The texture is not bindless resident
	IsBoundToTMU = Result && TexInfo[Multi].CurrentCacheID == Info.CacheID && TexInfo[Multi].NoSmooth == NoSmooth;

	// already cached but the texture data may have changed
	if (Info.bRealtimeChanged)
	{
		if (!Info.Texture)
		{
			IsTextureDataStale = TRUE;
			return Result;
		}

		if (Result)
		{
#if ENGINE_VERSION==227
			IsTextureDataStale = Info.RenderTag != Result->RealtimeChangeCount;
#elif UNREAL_TOURNAMENT_OLDUNREAL
			IsTextureDataStale = Info.Texture->RealtimeChangeCount != Result->RealtimeChangeCount;
#else
			IsTextureDataStale = TRUE;
#endif

			if (ShouldResetStaleState)
			{
#if ENGINE_VERSION==227
				Result->RealtimeChangeCount = Info.RenderTag;
#elif UNREAL_TOURNAMENT_OLDUNREAL
				Result->RealtimeChangeCount = Info.Texture->RealtimeChangeCount;
#endif
			}
		}
		else
		{
			IsTextureDataStale = TRUE;
		}
	}

	return Result;
}

#if UNREAL_TOURNAMENT_OLDUNREAL
UBOOL UXOpenGLRenderDevice::SupportsTextureFormat(ETextureFormat Format)
{
	switch( Format )
	{
		case TEXF_P8:
		case TEXF_RGBA7:
		case TEXF_RGB8:
		case TEXF_BGRA8:
			return true;
		case TEXF_BC1:
		case TEXF_BC2:
		case TEXF_BC3:
		case TEXF_BC4:
		case TEXF_BC4_S:
		case TEXF_BC5:
		case TEXF_BC5_S:
# ifndef __LINUX_ARM__
		case TEXF_BC6H_S:
		case TEXF_BC6H:
		case TEXF_BC7:
# endif
			return SupportsTC;
		default:
			return false;
	}
}

// called when we need to re-upload a part of a texture
void UXOpenGLRenderDevice::UpdateTextureRect(FTextureInfo& Info, INT U, INT V, INT UL, INT VL)
{
	guard(UXOpenGLRenderDevice::UpdateTextureRect);

	if ((Info.NumMips <= 0) || !Info.Mips[0]->DataPtr)
		return;

	BOOL IsResidentBindlessTexture = FALSE, IsBoundToTMU = FALSE, IsTextureDataStale = FALSE;
	FCachedTexture* Bind = GetCachedTextureInfo(-1, Info, PF_None, IsResidentBindlessTexture, IsBoundToTMU, IsTextureDataStale, FALSE);

	// Just upload the full texture if we have never uploaded it before
	if (!Bind)
		return;

	// We're about to re-upload new data into this texture (and, if it's not bindless-resident, also
	// rebind it to the temporary upload slot below). Either way, any draw calls we've already batched
	// up but not yet issued were built expecting the OLD contents/binding, so flush them now -- this
	// has to happen regardless of bindless residency, since a bindless-resident texture's pending
	// batch dependency is on its *contents*, not on which TMU it's bound to. Complex_Prog and
	// Gouraud_Prog can each independently have pending draws referencing this texture, so both need
	// draining here, not just whichever one is currently active.
	FlushBatchedPrograms();

	// Use TMU 8 as a temporary storage location
	if (!IsResidentBindlessTexture)
	{
		BindTextureAndSampler(UploadIndex, Bind);
		TexInfo[UploadIndex].CurrentCacheID = Info.CacheID;
		TexInfo[UploadIndex].BindlessTexHandle = Bind->BindlessTexHandle;
	}

	Info.bRealtimeChanged = 0;

	FMemMark Mark(GMem);
	INT DataBlock = FTextureBlockBytes(Info.Format);
	INT DataSize = FTextureBytes(Info.Format, UL, VL);
	auto Data = new(GMem, DataSize) BYTE;

	INT USize = Info.Mips[0]->USize;
	BYTE* Input = Info.Mips[0]->DataPtr + (USize * V + U) * DataBlock;
	BYTE* Output = Data;
	BYTE* OutputEnd = Output + DataSize;
	while (Output < OutputEnd)
	{
		appMemcpy(Output, Input, UL * DataBlock);
		Input += USize * DataBlock;
		Output += UL * DataBlock;
	}

	UploadTexture(Info, Bind, PF_None, false, IsResidentBindlessTexture, TRUE, U, V, UL, VL, Data);

	Mark.Pop();

	unguard;
}
#endif

void UXOpenGLRenderDevice::SetNoTexture( INT Multi )
{
	guard(UXOpenGLRenderDevice::SetNoTexture);
	if( TexInfo[Multi].CurrentCacheID != 0 )
	{
		glBindTexture( GL_TEXTURE_2D, 0 );
		TexInfo[Multi].CurrentCacheID = 0;
	}
	unguard;
}

void UXOpenGLRenderDevice::SetSampler(GLuint Sampler, FTextureInfo& Info, UBOOL SkipMipmaps, UBOOL IsLightOrFogMap, UBOOL NoSmooth)
{
	guard(UXOpenGLRenderDevice::SetSampler);

#if ENGINE_VERSION==227
	if (Info.UClampMode)
		glSamplerParameteri(Sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);

	if (Info.VClampMode)
		glSamplerParameteri(Sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#endif // ENGINE_VERSION

	// Also set for light and fogmaps.
	// The clamp goes on the sampler: a bound sampler, as a bindless handle made with it, takes the place of the
	// texture's own wrap state.
    if ( IsLightOrFogMap )
    {
        glSamplerParameteri( Sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
        glSamplerParameteri( Sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
    }

	// Set texture sampler state.
	if (NoSmooth)
	{
		// "PF_NoSmooth" implies that the worst filter method is used, so have to do this (even if NoFiltering is set) in order to get the expected results.
		glSamplerParameteri(Sampler, GL_TEXTURE_MIN_FILTER, SkipMipmaps ? GL_NEAREST : GL_NEAREST_MIPMAP_NEAREST);
		glSamplerParameteri(Sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}
	else
	{
		if (NoFiltering)
			return;

		glSamplerParameteri(Sampler, GL_TEXTURE_MIN_FILTER, SkipMipmaps ? GL_LINEAR : (UseTrilinear ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST));
		glSamplerParameteri(Sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

		if (MaxAnisotropy != 0.f)
			glSamplerParameterf(Sampler, GL_TEXTURE_MAX_ANISOTROPY, MaxAnisotropy);

		if (LODBias != 0.f)
			glSamplerParameteri(Sampler, GL_TEXTURE_LOD_BIAS, appRound(LODBias));

	}
	unguard;
}

#if ENGINE_VERSION==1100
static FName UserInterface = FName(TEXT("UserInterface"), FNAME_Intrinsic);
#endif

#if XOGL_UE1_V4XX
#include "decompress.h" // DXT block decoder from gl4es (Benjamin Dobell, Matthäus G. Chajdas; MIT)
// Decodes a DXT1 mip to tightly packed W x H RGBA8, for DXT1 sizes that are not multiples of 4, which
// WebGL rejects in glCompressedTexImage2D. The decoder writes whole 4x4 blocks, so Dst holds the padded
// image (((W+3)&~3) * ((H+3)&~3) DWORDs) before the rows are compacted to a W stride.
static void XOpenGLDecodeDXT1Image(const BYTE* Src, INT W, INT H, DWORD* Dst)
{
	const INT PW = (W + 3) & ~3; // block-padded width
	const INT PH = (H + 3) & ~3; // block-padded height
	int SimpleAlpha = 0, ComplexAlpha = 0;
	const BYTE* Block = Src;
	for (INT y = 0; y < PH; y += 4)
		for (INT x = 0; x < PW; x += 4)
		{
			DecompressBlockDXT1((uint32_t)x, (uint32_t)y, (uint32_t)PW, Block, 1, &SimpleAlpha, &ComplexAlpha, (uint32_t*)Dst);
			Block += 8;
		}
	// Compact padded PW-stride rows down to a tight W-stride image (drop the block padding on the right).
	if (PW != W)
		for (INT y = 0; y < H; y++)
			memmove(Dst + (size_t)y * W, Dst + (size_t)y * PW, (size_t)W * sizeof(DWORD));
}
#endif

#if XOPENGL_TRANSCODE
#include "decompress.h" // DXT block decoder from gl4es (Benjamin Dobell, Matthäus G. Chajdas; MIT)
#include "ProcessRGB.hpp" // etcpak (Bartosz Taudul; BSD-3-Clause)
#include "astcenc.h" // ARM astc-encoder (Apache-2.0)
bool XOpenGLEncodeASTC(astcenc_context* Context, void* Pixels, unsigned int Width, unsigned int Height, uint8_t* Out, size_t Size); // ASTCEncoder.cpp
// Transcodes a DXT1 mip for a GPU without S3TC (UXOpenGLRenderDevice::DXT1Transcode): the gl4es decoder, then
// astcenc to ASTC 4x4 or etcpak to ETC2 RGB. Work holds the block-padded decode (((W+3)&~3) * ((H+3)&~3)
// DWORDs) followed by the blocks, which are returned with their size in Size; NULL when the encoder fails.
static BYTE* XOpenGLTranscodeDXT1(const BYTE* Src, INT W, INT H, BYTE* Work, BYTE Transcode, astcenc_context* ASTCContext, GLsizei& Size)
{
	const INT PW = (W + 3) & ~3;
	const INT PH = (H + 3) & ~3;
	DWORD* Pixels = (DWORD*)Work;
	BYTE* Blocks = Work + (size_t)PW * PH * 4;
	int SimpleAlpha = 0, ComplexAlpha = 0;
	for (INT y = 0; y < PH; y += 4)
		for (INT x = 0; x < PW; x += 4)
		{
			DecompressBlockDXT1((uint32_t)x, (uint32_t)y, (uint32_t)PW, Src, 0, &SimpleAlpha, &ComplexAlpha, (uint32_t*)Pixels);
			Src += 8;
		}
	if (Transcode == UXOpenGLRenderDevice::DXT1_ASTC4x4)
	{
		Size = (PW / 4) * (PH / 4) * 16;
		return XOpenGLEncodeASTC(ASTCContext, Pixels, (unsigned int)PW, (unsigned int)PH, Blocks, (size_t)Size) ? Blocks : NULL;
	}
	// The decoder writes red in the low byte; etcpak's ETC encoders read blue there.
	for (INT i = 0; i < PW * PH; i++)
		Pixels[i] = (Pixels[i] & 0xFF00FF00) | ((Pixels[i] & 0xFF) << 16) | ((Pixels[i] >> 16) & 0xFF);
	CompressEtc2Rgb((const uint32_t*)Pixels, (uint64_t*)Blocks, (uint32_t)((PW / 4) * (PH / 4)), (size_t)PW, true);
	Size = (PW / 4) * (PH / 4) * 8;
	return Blocks;
}
#endif

void UXOpenGLRenderDevice::SetTextureHandleResidency(GLuint64 Handle, BOOL& IsResident, BOOL MakeResident)
{
	if (!Handle || IsResident == MakeResident)
		return;
	if (MakeResident)
		glMakeTextureHandleResidentARB(Handle);
	else
		glMakeTextureHandleNonResidentARB(Handle);
	IsResident = MakeResident;
	NumResidentTexHandles += MakeResident ? 1 : -1;
}

BOOL UXOpenGLRenderDevice::UploadTexture(FTextureInfo& Info, FCachedTexture* Bind, DWORD PolyFlags, BOOL IsFirstUpload, BOOL IsBindlessTexture, BOOL PartialUpload, INT U, INT V, INT UL, INT VL, BYTE* TextureData)
{
	// stijn: this texture's bindless handle is currently resident, and we're about to modify its
	// contents. Doing this without revoking residency is apparently undefined behavior, but the
	// NVIDIA drivers tolerate it without complaining. The AMD drivers also tolerate it, but
	// performance tanks if we do it.
	// By revoking residency here, bindless+ssbo+persistent buffers+indirect draw becomes the fastest
	// rendering path on AMD too...
	// We only do this on AMD though. Toggling residency on every re-upload made performance tank on
	// Linux+NVIDIA (especially with __GL_THREADED_OPTIMIZATIONS), and NVIDIA doesn't need it.
	const BOOL ToggleResidency = IsAMD && IsBindlessTexture && Bind->BindlessTexHandle && Bind->BindlessTexResident;
	const BOOL ToggleNoSmoothResidency = IsAMD && IsBindlessTexture && Bind->NoSmoothBindlessTexHandle && Bind->NoSmoothBindlessTexResident;
	if (ToggleResidency)
		SetTextureHandleResidency(Bind->BindlessTexHandle, Bind->BindlessTexResident, FALSE);
	if (ToggleNoSmoothResidency)
		SetTextureHandleResidency(Bind->NoSmoothBindlessTexHandle, Bind->NoSmoothBindlessTexResident, FALSE);

	if (IsBindlessTexture && !IsFirstUpload)
		Stats.ResidentTexReuploads++;

	bool UnsupportedTexture = false;

	if (Info.NumMips && !Info.Mips[0])
	{
		GWarn->Logf(TEXT("Encountered texture %s with invalid MipMaps!"), Info.Texture->GetPathName());
		Info.NumMips = 0;
		UnsupportedTexture = true;
	}
	else
	{
		// Find lowest mip level support.
		while (Bind->BaseMip<Info.NumMips && Max(Info.Mips[Bind->BaseMip]->USize, Info.Mips[Bind->BaseMip]->VSize)>MaxTextureSize)
		{
			Bind->BaseMip++;
		}

		if (Bind->BaseMip >= Info.NumMips)
		{
			GWarn->Logf(TEXT("Encountered oversize texture %s without sufficient mipmaps."), Info.Texture->GetPathName());
			UnsupportedTexture = true;
		}
	}

	if (SupportsLazyTextures)
		Info.Load();

	Info.bRealtimeChanged = 0;

	UBOOL UnpackSRGB = UseSRGBTextures && !(PolyFlags & PF_Modulated)
#if ENGINE_VERSION==1100 // Hack for DeusExUI.UserInterface.
		&& !(Info.Texture && Info.Texture->GetOuter() && Info.Texture->GetOuter()->GetFName() == UserInterface)
#endif
		;

	// Generate the palette.
	FColor  LocalPal[256];
	FColor* Palette = Info.Palette;// ? Info.Palette : LocalPal; // Save fallback for malformed P8.
	if (Info.Format == TEXF_P8)
	{
		if (!Info.Palette)
			appErrorf(TEXT("Encountered bogus P8 texture %s"), Info.Texture->GetFullName());

		if (PolyFlags & PF_Masked)
		{
			// kaufel: could have kept the hack to modify and reset Info.Palette[0], but opted against.
			appMemcpy(LocalPal, Info.Palette, 256 * sizeof(FColor));
			LocalPal[0] = FColor(0, 0, 0, 0);
			Palette = LocalPal;
		}
	}

	// Download the texture.
	// If !0 allocates the requested amount of memory (and frees it afterwards).
	DWORD MinComposeSize = 0;

	GLuint InternalFormat = UnpackSRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
	GLuint SourceFormat = GL_RGBA;
	GLuint SourceType   = GL_UNSIGNED_BYTE;

	if (!SupportsS3TC && FIsCompressedFormat(Info.Format) && !(DXT1Transcode != DXT1_None && (BYTE)Info.Format == TEXF_BC1))
		UnsupportedTexture = true;

#if XOGL_UE1_V4XX
	// On WebGL, DXT1 whose base size is not a multiple of 4 is decoded to RGBA8 (XOpenGLDecodeDXT1Image);
	// block-aligned DXT1 uploads compressed.
	const bool DecodeDXT1 = IsWebGL() && DXT1Transcode == DXT1_None && !UnsupportedTexture && (BYTE)Info.Format == TEXF_BC1 &&
		((Info.Mips[Bind->BaseMip]->USize & 3) || (Info.Mips[Bind->BaseMip]->VSize & 3));
#else
	const bool DecodeDXT1 = false;
#endif

	// Unsupported can already be set in case of only too large mip maps available.
	if (!UnsupportedTexture)
	{
		switch ((BYTE)Info.Format) //!!
		{
			// P8 -- Default palettized texture format.
		case TEXF_P8:
			MinComposeSize = Info.Mips[Bind->BaseMip]->USize * Info.Mips[Bind->BaseMip]->VSize * 4;
			InternalFormat = UnpackSRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
			SourceFormat = GL_RGBA;
			break;

			// TEXF_BGRA8_LM used for Light and FogMaps.
		case TEXF_BGRA8_LM:
			MinComposeSize = Info.Mips[Bind->BaseMip]->USize * Info.Mips[Bind->BaseMip]->VSize * 4;
			InternalFormat = GL_RGBA8;
			if (OpenGLVersion == GL_Core)
			  SourceFormat = GL_BGRA; // desktop GL uploads the BGRA data as is
			else
			  SourceFormat = GL_RGBA; // ES has no GL_BGRA source format; the ES shaders swizzle light and fog maps
			break;
#if ENGINE_VERSION==227
			// RGB10A2_LM. Used for HDLightmaps.
		case TEXF_RGB10A2_LM:
			MinComposeSize = Info.Mips[Bind->BaseMip]->USize * Info.Mips[Bind->BaseMip]->VSize * 4;
			InternalFormat = GL_RGB10_A2;
			SourceFormat = GL_RGBA;
			SourceType = GL_UNSIGNED_INT_2_10_10_10_REV; // This seems to make alpha to be placed in the right spot.
			break;
#endif
			// TEXF_R5G6B5 (Just to make 0x02 supported).
		case TEXF_R5G6B5:
			InternalFormat = GL_RGB;
			SourceFormat = GL_RGB;
			SourceType = GL_UNSIGNED_SHORT_5_6_5_REV;

			// RGB8/RGBA8 -- (used f.e. for DefPreview), also used by Brother Bear.
		case TEXF_RGB8:
			InternalFormat = UnpackSRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
			SourceFormat = GL_RGB; // stijn: was GL_RGB, then became GL_BGR, then turned back into GL_RGB after a discussion with Han on 25 OCT 2020. Brother bear definitely uses the GL_RGB pixel format for this one.
			break;
		case TEXF_RGBA8_:
			SourceFormat = GL_RGBA;
			break;

			// stijn: this was case TEXF_RGBA8 before, but TEXF_RGBA8 is a synonym for TEXF_BGRA8. The pixel format is actually BGRA8, though, so we might as well use that
		case TEXF_BGRA8:
			InternalFormat = UnpackSRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
			MinComposeSize = Info.Mips[Bind->BaseMip]->USize * Info.Mips[Bind->BaseMip]->VSize * 4;
			SourceFormat = (OpenGLVersion == GL_Core) ? GL_BGRA : GL_RGBA; // ES has no GL_BGRA source format: the unpack loop swaps B and R
			break;

#if ENGINE_VERSION==227 && !defined(__LINUX_ARM__)
		case TEXF_RGBA16:
			InternalFormat = GL_RGBA16;
			SourceFormat = GL_RGBA;
			SourceType = GL_UNSIGNED_SHORT;
			break;
#endif
		case TEXF_RGB16_:
			InternalFormat = GL_RGBA16;
			SourceFormat = GL_RGBA;
			SourceType = GL_UNSIGNED_SHORT;
			break;
			// S3TC -- Ubiquitous Extension.
		case TEXF_BC1:
#if XOPENGL_TRANSCODE
			if (DXT1Transcode != DXT1_None)
			{
				// Compose holds a mip's block-padded decode and its blocks (XOpenGLTranscodeDXT1): 4 + 1 bytes a texel.
				MinComposeSize = ((Info.Mips[Bind->BaseMip]->USize + 3) & ~3) * ((Info.Mips[Bind->BaseMip]->VSize + 3) & ~3) * 5;
				if (DXT1Transcode == DXT1_ASTC4x4)
					InternalFormat = UnpackSRGB ? GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR : GL_COMPRESSED_RGBA_ASTC_4x4_KHR;
				else InternalFormat = UnpackSRGB ? GL_COMPRESSED_SRGB8_ETC2 : GL_COMPRESSED_RGB8_ETC2;
				break;
			}
#endif
#if XOGL_UE1_V4XX
			if (DecodeDXT1)
			{
				// Decoded to RGBA8 and uploaded uncompressed; Compose holds the block-padded decode.
				MinComposeSize = ((Info.Mips[Bind->BaseMip]->USize + 3) & ~3) * ((Info.Mips[Bind->BaseMip]->VSize + 3) & ~3) * 4;
				InternalFormat = UnpackSRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
				SourceFormat = GL_RGBA;
				SourceType = GL_UNSIGNED_BYTE;
				break;
			}
#endif
			if (OpenGLVersion == GL_Core)
			{
				/*
				Rather than expose a separate "sRGB_compression" extension, it makes more sense to specify a dependency between EXT_texture_compression_s3tc
				and EXT_texture_sRGB extension such that when BOTH extensions are exposed, the GL_COMPRESSED_SRGB*_S3TC_DXT*_EXT tokens are accepted.
				*/
				if (UnpackSRGB)
				{
					InternalFormat = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT;
					break;
				}
			}
			InternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
			break;

#if ENGINE_VERSION==227 || UNREAL_TOURNAMENT_OLDUNREAL
		case TEXF_BC2:
			if (OpenGLVersion == GL_Core)
			{
				if (UnpackSRGB)
				{
					InternalFormat = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT;
					break;
				}
				InternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
				break;
			}
			else
			{
				InternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT3_ANGLE;
				break;
			}

		case TEXF_BC3:
			if (OpenGLVersion == GL_Core)
			{
				if (UnpackSRGB)
				{
					InternalFormat = GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT;
					break;
				}
				InternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
				break;
			}
			else
			{
				InternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT5_ANGLE;
				break;
			}

			// RGTC -- Core since OpenGL 3.0. Also available on Direct3D 10. Not in GLES it seems.
		case TEXF_BC4:
			InternalFormat = GL_COMPRESSED_RED_RGTC1;
			break;
		case TEXF_BC4_S:
			InternalFormat = GL_COMPRESSED_SIGNED_RED_RGTC1;
			break;
		case TEXF_BC5:
			InternalFormat = GL_COMPRESSED_RG_RGTC2;
			// TODO: stijn: Fix up the blue channel here!
			// if (In.TextureFormat == )" << TEXF_BC5 << R"(u) // BC5 (GL_COMPRESSED_RG_RGTC2) compression
			//	Color.b = sqrt(1.0 - Color.r * Color.r + Color.g * Color.g);
			break;
		case TEXF_BC5_S:
			InternalFormat = GL_COMPRESSED_SIGNED_RG_RGTC2;
			break;

			// BPTC Core since 4.2. BC6H and BC7 in D3D11.
#ifndef __LINUX_ARM__
		case TEXF_BC6H:
			InternalFormat = GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT; //BC6H
			break;
		case TEXF_BC6H_S:
			InternalFormat = GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT; //BC6H
			break;
		case TEXF_BC7:
			if (UnpackSRGB)
			{
				InternalFormat = GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM;
				break;
			}
			InternalFormat = GL_COMPRESSED_RGBA_BPTC_UNORM; //BC7
			break;
#endif

#endif
			// Default: Mark as unsupported.
		default:
			GWarn->Logf(TEXT("Unknown texture format %s on texture %s."), *FTextureFormatString(Info.Format), Info.Texture->GetPathName());
			UnsupportedTexture = true;
			break;
		}
	}

	// If not supported make sure we have enough compose mem for a fallback texture.
	if (UnsupportedTexture)
	{
		// 256x256 RGBA texture.
		MinComposeSize = 256 * 256 * 4;
	}

	// Allocate or enlarge compose memory if needed.
	guard(AllocateCompose);
	if (MinComposeSize > ComposeSize)
	{
		Compose = (BYTE*)appRealloc(Compose, MinComposeSize, TEXT("Compose"));
		if (!Compose)
			appErrorf(TEXT("Failed to allocate memory for texture compose."));
		ComposeSize = MinComposeSize;
	}
	unguard;

	// Unpack texture data.
	INT MaxLevel = -1;
	if (PartialUpload && TextureData)
	{
		if (!IsBindlessTexture)
			glTexSubImage2D(GL_TEXTURE_2D, ++MaxLevel, U, V, UL, VL, SourceFormat, SourceType, TextureData);
		else glTextureSubImage2D(Bind->Id, ++MaxLevel, U, V, UL, VL, SourceFormat, SourceType, TextureData);

		//debugf(TEXT("Partially reuploaded texture - U %d - V %d - UL %d - VL %d - Name %s"), U, V, UL, VL, *FObjectName(Info.Texture));
	}
	else if (!UnsupportedTexture)
	{
		guard(Unpack texture data);
		for (INT MipIndex = Bind->BaseMip; MipIndex < Info.NumMips; MipIndex++)
		{
			// Convert the mipmap.
			FMipmapBase* Mip = Info.Mips[MipIndex];
			BYTE* ImgSrc = NULL;
			GLsizei      CompImageSize = 0; // !0 also enables use of glCompressedTex[Sub]Image2D.
			GLsizei      USize = Mip->USize;
			GLsizei      VSize = Mip->VSize;

			if (Mip && Mip->DataPtr)
			{
				switch ((BYTE)Info.Format) //!!
				{
					// P8 -- Default palettized texture format.
				case TEXF_P8:
					guard(ConvertP8_RGBA8888);
					ImgSrc = Compose;
					DWORD* Ptr = (DWORD*)Compose;
					INT Count = USize * VSize;
					for (INT i = 0; i < Count; i++)
						*Ptr++ = GET_COLOR_DWORD(Palette[Mip->DataPtr[i]]);
					unguard;
					break;

					// TEXF_BGRA8_LM used by light and fogmaps.
				case TEXF_BGRA8_LM:
					guard(ConvertBGRA7777_RGBA8888);
					if (OpenGLVersion == GL_Core)
					{
						ImgSrc = Mip->DataPtr;
					}
					else // GL ES can't do BGRA so we need to swap the colors here
					{
						ImgSrc = Compose;
						DWORD* Ptr = (DWORD*)Compose;
						INT Count = USize * VSize;
						for (INT i = 0; i < Count; i++)
						{
							FColor Color = ((FColor*)Mip->DataPtr)[i];
							/* no R<->B swap: the ES complex shader reads light and fog maps with a .bgr swizzle */
							*Ptr++ = *(DWORD*)&Color;
						}
					}
					unguard;
					break;

#if ENGINE_VERSION==227
					// RGB9.
				case TEXF_RGB10A2_LM:
					ImgSrc = Mip->DataPtr;
					break;
#endif

					// RGB8/RGBA8 -- Actually used by Brother Bear.
				case TEXF_RGB8:
				case TEXF_RGBA8_:
#if ENGINE_VERSION==227
				case TEXF_RGBA16:
				case TEXF_RGB16_:
#endif
					ImgSrc = Mip->DataPtr;
					break;

				// TEXF_BGRA8: ES has no GL_BGRA source format, so B and R are swapped into Compose and the
				// data is uploaded as GL_RGBA; desktop GL uploads it as GL_BGRA.
				case TEXF_BGRA8:
					if (OpenGLVersion == GL_Core)
						ImgSrc = Mip->DataPtr;
					else
					{
						ImgSrc = Compose;
						DWORD* PtrB = (DWORD*)Compose;
						INT CountB = USize * VSize;
						for (INT i = 0; i < CountB; i++)
						{
							FColor Color = ((FColor*)Mip->DataPtr)[i];
							Exchange(Color.R, Color.B);
							*PtrB++ = *(DWORD*)&Color;
						}
					}
					break;

					// S3TC -- Ubiquitous Extension. Was TEXF_DXTx before
				case TEXF_BC1:
#if XOPENGL_TRANSCODE
					if (DXT1Transcode != DXT1_None)
					{
						ImgSrc = XOpenGLTranscodeDXT1(Mip->DataPtr, USize, VSize, Compose, DXT1Transcode, ASTCContext, CompImageSize);
						if (!ImgSrc)
						{
							GWarn->Logf(TEXT("XOpenGL: transcoding %s failed"), Info.Texture->GetFullName());
							ImgSrc = Compose; // the decode: wrong, but in bounds
						}
						break;
					}
#endif
#if XOGL_UE1_V4XX
					if (DecodeDXT1)
					{
						// Decode this mip to RGBA8; CompImageSize stays 0, so the uncompressed upload path (with
						// the RGBA8 InternalFormat from the format switch) is used.
						XOpenGLDecodeDXT1Image(Mip->DataPtr, USize, VSize, (DWORD*)Compose);
						ImgSrc = Compose;
						break;
					}
#endif
#if ENGINE_VERSION==227 || UNREAL_TOURNAMENT_OLDUNREAL
				case TEXF_BC2:
				case TEXF_BC3:
					// RGTC -- Core since OpenGL 3.0. Also available on Direct3D 10.
				case TEXF_BC4:
				case TEXF_BC4_S:
				case TEXF_BC5:
				case TEXF_BC5_S:
				case TEXF_BC6H:
				case TEXF_BC6H_S:
				case TEXF_BC7:
					CompImageSize = FTextureBytes(Info.Format, USize, VSize);
#else
					// FTextureBytes is OldUnreal-only; v400 reaches this case only for DXT1 (TEXF_BC1), which
					// is 8 bytes per 4x4 block.
					CompImageSize = Max(1, (USize + 3) / 4) * Max(1, (VSize + 3) / 4) * 8;
#endif
					ImgSrc = Mip->DataPtr;
					break;

					// Should not happen (TM).
				default:
					appErrorf(TEXT("Unpacking unknown format %s on %s."), *FTextureFormatString(Info.Format), Info.Texture->GetFullName());
					break;
				}
			}
			else
			{
#if XOGL_UE1_V4XX
				// v400 has no appMsgf; just log (this is an editor-only diagnostic).
				if (GIsEditor)
					GWarn->Logf(TEXT("Unpacking %s on %s failed due to invalid data."), *FTextureFormatString(Info.Format), Info.Texture->GetFullName());
#else
				if (GIsEditor)
					appMsgf(TEXT("Unpacking %s on %s failed due to invalid data."), *FTextureFormatString(Info.Format), Info.Texture->GetFullName());
#endif
				else
					GWarn->Logf(TEXT("Unpacking %s on %s failed due to invalid data."), *FTextureFormatString(Info.Format), Info.Texture->GetFullName());
				break;
			}

			// Upload texture.
			if (!IsFirstUpload)
			{
				if (CompImageSize)
				{
					if (!IsBindlessTexture)
						glCompressedTexSubImage2D(GL_TEXTURE_2D, ++MaxLevel, 0, 0, USize, VSize, InternalFormat, CompImageSize, ImgSrc);
					else glCompressedTextureSubImage2D(Bind->Id, ++MaxLevel, 0, 0, USize, VSize, SourceFormat, SourceType, ImgSrc);
				}
				else
				{
					if (!IsBindlessTexture)
						glTexSubImage2D(GL_TEXTURE_2D, ++MaxLevel, 0, 0, USize, VSize, SourceFormat, SourceType, ImgSrc);
					else glTextureSubImage2D(Bind->Id, ++MaxLevel, 0, 0, USize, VSize, SourceFormat, SourceType, ImgSrc);
				}
			}
			else
			{
				if (CompImageSize)
				{
					if (GenerateMipMaps)
					{
						glCompressedTexImage2D(GL_TEXTURE_2D, 0, InternalFormat, USize, VSize, 0, CompImageSize, ImgSrc);
						glGenerateMipmap(GL_TEXTURE_2D);
						MaxLevel = Info.NumMips;
						break;
					}
					else
					{
						glCompressedTexImage2D(GL_TEXTURE_2D, ++MaxLevel, InternalFormat, USize, VSize, 0, CompImageSize, ImgSrc);
					}
				}
				else
				{
					if (GenerateMipMaps)
					{
						glTexImage2D(GL_TEXTURE_2D, 0, InternalFormat, USize, VSize, 0, SourceFormat, SourceType, ImgSrc);
						glGenerateMipmap(GL_TEXTURE_2D); // generate a complete set of mipmaps for a texture object
						MaxLevel = Info.NumMips;
						break;
					}
					else
					{
						glTexImage2D(GL_TEXTURE_2D, ++MaxLevel, InternalFormat, USize, VSize, 0, SourceFormat, SourceType, ImgSrc);
					}
				}
			}
			if (GenerateMipMaps)
				break;
		}
		unguardf((TEXT("Unpacking %s on %s crashed due to invalid data."), *FTextureFormatString(Info.Format), Info.Texture->GetFullName()));

		// This should not happen. If it happens, a sanity check is missing above.
		if (!GenerateMipMaps && MaxLevel == -1)
			GWarn->Logf(TEXT("No mip map unpacked for texture %s."), Info.Texture->GetPathName());
	}

	// Create and unpack a chequerboard fallback texture texture for an unsupported format.
	guard(Unsupported);
	if (UnsupportedTexture)
	{
		check(Compose);
		check(ComposeSize >= 64 * 64 * 4);
		DWORD PaletteBM[16] =
		{
			0x00000000u, 0x000000FFu, 0x0000FF00u, 0x0000FFFFu,
			0x00FF0000u, 0x00FF00FFu, 0x00FFFF00u, 0x00FFFFFFu,
			0xFF000000u, 0xFF0000FFu, 0xFF00FF00u, 0xFF00FFFFu,
			0xFFFF0000u, 0xFFFF00FFu, 0xFFFFFF00u, 0xFFFFFFFFu,
		};
		MaxLevel = 0;
		DWORD* Ptr = (DWORD*)Compose;
		for (INT i = 0; i < (256 * 256); i++)
			*Ptr++ = PaletteBM[(i / 16 + i / (256 * 16)) % 16]; //

		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, Compose);
	}
	unguard;

#if XOPENGL_TRANSCODE
	// DXT data loses nothing at ASTC's 8-bit decode precision, which samples faster than the default 16-bit.
	if (IsFirstUpload && !IsBindlessTexture && !UnsupportedTexture && SupportsASTCDecodeMode
		&& DXT1Transcode == DXT1_ASTC4x4 && (BYTE)Info.Format == TEXF_BC1)
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_ASTC_DECODE_PRECISION_EXT, GL_RGBA8);
#endif

	// Set max level.
	// Not for a texture that already has a bindless handle, though:
	// - We upload those with DSA and never bind them, so glTexParameteri would change whatever texture
	//   is bound to the active unit instead. With bindless on, that's some other, resident texture,
	//   modified without revoking its residency first.
	// - ARB_bindless_texture freezes a texture's parameters once a handle exists for it (TexParameter*
	//   on it is INVALID_OPERATION), so there's no correct way to change MAX_LEVEL here anyway.
	// Bind->MaxLevel keeps describing what the texture really has.
	if (!IsBindlessTexture && (IsFirstUpload || Bind->MaxLevel != MaxLevel))
	{
		Bind->MaxLevel = MaxLevel;
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, MaxLevel);
	}

	// Cleanup.
	if (SupportsLazyTextures)
		Info.Unload();

	if (ToggleResidency)
		SetTextureHandleResidency(Bind->BindlessTexHandle, Bind->BindlessTexResident, TRUE);
	if (ToggleNoSmoothResidency)
		SetTextureHandleResidency(Bind->NoSmoothBindlessTexHandle, Bind->NoSmoothBindlessTexResident, TRUE);

	return !UnsupportedTexture;
}

void UXOpenGLRenderDevice::GenerateTextureAndSampler(FCachedTexture* Bind)
{
	glGenTextures(1, &Bind->Id);

	if (!Bind->Sampler)
		glGenSamplers(1, &Bind->Sampler);
}

void UXOpenGLRenderDevice::BindTextureAndSampler(INT Multi, FCachedTexture* Bind, UBOOL NoSmooth)
{
	glActiveTexture(GL_TEXTURE0 + Multi);
	glBindTexture(GL_TEXTURE_2D, Bind->Id);
	glBindSampler(Multi, NoSmooth ? Bind->NoSmoothSampler : Bind->Sampler);
}

void UXOpenGLRenderDevice::SetTexture(INT Multi, FTextureInfo& Info, DWORD PolyFlags, FLOAT PanBias)
{
	guard(UXOpenGLRenderDevice::SetTexture);

	if (ActiveProgram <= No_Prog)
        return;

	// Set panning.
	FTexInfo& Tex = TexInfo[Multi];
	Tex.UPan      = Info.Pan.X + PanBias*Info.UScale;
	Tex.VPan      = Info.Pan.Y + PanBias*Info.VScale;

    // Account for all the impact on scale normalization.
	Tex.UMult = 1.f / (Info.UScale * static_cast<FLOAT>(Info.USize));
	Tex.VMult = 1.f / (Info.VScale * static_cast<FLOAT>(Info.VSize));

	STAT(clockFast(Stats.BindCycles));

	// Check if the texture is already bound to the correct TMU
	BOOL IsResidentBindlessTexture = FALSE, IsBoundToTMU = FALSE, IsTextureDataStale = FALSE;
	FCachedTexture* Bind = GetCachedTextureInfo(Multi, Info, PolyFlags, IsResidentBindlessTexture, IsBoundToTMU, IsTextureDataStale, TRUE);

	const UBOOL NoSmooth = DrawsNoSmooth(Multi, PolyFlags);

	// Bail out early if the texture is fully up-to-date
	if (Bind && (IsResidentBindlessTexture || IsBoundToTMU) && !IsTextureDataStale)
	{
		Bind->LastUsedFrame = TextureCacheFrame;
		Tex.BindlessTexHandle = NoSmooth ? Bind->NoSmoothBindlessTexHandle : Bind->BindlessTexHandle;
		STAT(unclockFast(Stats.BindCycles));
		return;
	}

	// stijn: we didn't bail out above, so *something* about this texture is about to change: either
	// we're binding a different texture to TMU Multi, or we're about to re-upload new data into a
	// texture that's already bound/resident somewhere (IsTextureDataStale). Either way, any draw calls
	// we've already batched up but not yet issued were built expecting the OLD binding/contents, so
	// flush them now, before we touch anything. This covers the bindless-resident-but-stale case too,
	// which is the one case where we won't end up calling BindTextureAndSampler below at all.
	// Complex_Prog and Gouraud_Prog both funnel through this same function using the same texture
	// index constants, so either one can independently have pending draws depending on the old
	// binding/contents.
	// If we're re-uploading an existing texture, pending draws may sample it through any unit (or
	// through its bindless handle), so drain both programs. If we're just binding a different
	// texture to TMU Multi, only draws that sample TMU Multi care.
	const bool WillChangeExistingContents = Bind && Bind->Id && (Info.bRealtimeChanged || IsTextureDataStale);
	if (WillChangeExistingContents)
		FlushBatchedPrograms();
	else
		FlushProgramsUsingTextureUnit(Multi);

    // Make current.
	Tex.CurrentCacheID   = Info.CacheID;
	Tex.NoSmooth         = NoSmooth;

	if (!Bind)
	{
		// Figure out OpenGL-related scaling for the texture.
		Bind = &BindMap->Set( Info.CacheID, FCachedTexture() );
		memset(Bind, 0, sizeof(FCachedTexture));

		// Diagnostic: what kind of texture is this?
		if (IsAtlasCacheID(Info.CacheID))
			CachedAtlasTextures++;
		else
			CachedTexturesByKind[GetCacheIDKind(Info.CacheID)]++;
	}

	UBOOL IsNewBind = Bind->Id == 0;
	UBOOL IsNewNoSmoothSampler = NoSmooth && Bind->NoSmoothSampler == 0;
	if (IsNewBind || IsNewNoSmoothSampler)
	{
		UBOOL SkipMipmaps = (!GenerateMipMaps && Info.NumMips == 1 && !AlwaysMipmap);
		UBOOL IsLightOrFogMap = Info.Format == TEXF_BGRA8_LM || Info.Format == TEXF_RGB10A2_LM;
		if (IsNewBind)
			GenerateTextureAndSampler(Bind);
		if (IsNewNoSmoothSampler)
			glGenSamplers(1, &Bind->NoSmoothSampler);
		BindTextureAndSampler(Multi, Bind, NoSmooth);
		if (IsNewBind)
			SetSampler(Bind->Sampler, Info, SkipMipmaps, IsLightOrFogMap, FALSE);
		if (IsNewNoSmoothSampler)
			SetSampler(Bind->NoSmoothSampler, Info, SkipMipmaps, IsLightOrFogMap, TRUE);
	}
	else if ((NoSmooth ? Bind->NoSmoothBindlessTexHandle : Bind->BindlessTexHandle) == 0)
	{
		BindTextureAndSampler(Multi, Bind, NoSmooth);
	}

	STAT(unclockFast(Stats.BindCycles));

	// Upload if needed.
	STAT(clockFast(Stats.ImageCycles));
	if( IsNewBind || Info.bRealtimeChanged || IsTextureDataStale )
		UploadTexture(Info, Bind, PolyFlags, IsNewBind, IsResidentBindlessTexture);

	GLuint64& BindlessTexHandle = NoSmooth ? Bind->NoSmoothBindlessTexHandle : Bind->BindlessTexHandle;
    if (UsingBindlessTextures && BindlessTexHandle == 0)
    {
        guard(MakeTextureHandleResident);
		BindlessTexHandle = glGetTextureSamplerHandleARB(Bind->Id, NoSmooth ? Bind->NoSmoothSampler : Bind->Sampler);

        if (!BindlessTexHandle)
        {
            GWarn->Logf(TEXT("Failed to get sampler for bindless texture: %s!"), Info.Texture ? Info.Texture->GetFullName() : TEXT("LightMap/FogMap"));
            BindlessTexHandle = 0;
        }
        else
        {
            SetTextureHandleResidency(BindlessTexHandle, NoSmooth ? Bind->NoSmoothBindlessTexResident : Bind->BindlessTexResident, TRUE);
        }

        unguard;
    }
    else if (IsNewBind)
    {
        Bind->BindlessTexHandle = 0;
        Bind->BindlessTexResident = FALSE;
        Bind->NoSmoothBindlessTexHandle = 0;
        Bind->NoSmoothBindlessTexResident = FALSE;
    }

	Tex.BindlessTexHandle = BindlessTexHandle;
	Bind->LastUsedFrame = TextureCacheFrame;

    CHECK_GL_ERROR();
	STAT(unclockFast(Stats.ImageCycles));
	unguard;
}

DWORD UXOpenGLRenderDevice::GetPolyFlagsAndDrawFlags(DWORD PolyFlags, DWORD& DrawFlags, BOOL RemoveOccludeIfSolid)
{
	if ((PolyFlags & (PF_RenderFog | PF_Translucent)) != PF_RenderFog)
		PolyFlags &= ~PF_RenderFog;

	if (!(PolyFlags & (PF_Translucent | PF_Modulated | PF_AlphaBlend | PF_Highlighted)))
		PolyFlags |= PF_Occlude;
	else if (RemoveOccludeIfSolid)
		PolyFlags &= ~PF_Occlude;
	// stijn: The skybox in zp01-umssakuracrashsite has PF_Translucent|PF_Masked. If we strip off PF_Masked here, the skybox renders incorrectly
	// TODO: stijn: reevaluate this. I think we needed this because we didn't select the masked version of the texture when
	// TODO: stijn: we rendered PF_Translucent (but D3D9Drv did)
	//else if (PolyFlags & (PF_Translucent | PF_AlphaBlend))
	//	PolyFlags &= ~PF_Masked;

	// fast path. If no relevant polyflags have changed since our previous query, then just return the same ShaderOptions as last time
	constexpr DWORD RelevantPolyFlags = (PF_Modulated | PF_RenderFog | PF_Masked | PF_Straight_AlphaBlend | PF_Premultiplied_AlphaBlend | PF_Unlit | PF_Translucent | PF_Environment);
	if ((CachedPolyFlags & RelevantPolyFlags) ^ (PolyFlags & RelevantPolyFlags))
	{
		DrawFlags = ShaderDrawFlags::DF_None;

		if (PolyFlags & PF_Modulated)
			DrawFlags |= ShaderDrawFlags::DF_Modulated;

		if (PolyFlags & PF_RenderFog)
			DrawFlags |= ShaderDrawFlags::DF_RenderFog;

		if (PolyFlags & PF_Masked)
			DrawFlags |= ShaderDrawFlags::DF_Masked;

		if (PolyFlags & (PF_Straight_AlphaBlend | PF_Premultiplied_AlphaBlend))
			DrawFlags |= ShaderDrawFlags::DF_AlphaBlended;

		if (PolyFlags & PF_Translucent)
			DrawFlags |= ShaderDrawFlags::DF_Translucent;

		if (PolyFlags & PF_Environment)
			DrawFlags |= ShaderDrawFlags::DF_Environment;

		CachedPolyFlags = PolyFlags;
		CachedDrawFlags = DrawFlags;
	}
	else
	{
		// nothing changed
		DrawFlags = CachedDrawFlags;
	}

    return PolyFlags;
}

#if XOGL_HP2
// HP2's blend semantics, as in its D3D7 driver (DrawTile, AdjustPolyFlags, SetBlending) and SoftDrv.
// DrawTriangles and DrawTile call it on entry, before GetPolyFlagsAndDrawFlags and SetBlend.
DWORD UXOpenGLRenderDevice::HP2AdjustPolyFlags(DWORD PolyFlags, UBOOL IsTile, FTextureInfo* Info)
{
	// The synthetic alpha-blend bit is driver-internal; content never sets it.
	PolyFlags &= ~PF_XOGL_AlphaBlend;

	// Tiles with an alpha palette (HUD/menu fades, spell icons) blend premultiplied like D3D7
	// (PF_Highlighted -> GL_ONE, GL_ONE_MINUS_SRC_ALPHA in SetBlend). Tested on the incoming flags, as D3D7
	// does, so a PF_Highlighted|PF_Translucent tile stays straight alpha below.
	if (IsTile && Info && Info->Palette && Info->Palette[128].A != 255 && !(PolyFlags & PF_Translucent))
		PolyFlags |= PF_Highlighted;

	// PF_Highlighted|PF_Translucent = straight alpha ("post-multiplied source", D3D7 SRCALPHA/INVSRCALPHA):
	// fading actors (AActor::Opacity < 1, alpha in Light.W, colour not premultiplied). Must be decided
	// before SetBlend's "PF_Translucent wins" order, which would draw them as additive ghosts. With
	// PF_Masked, follow SoftDrv: drop the pair and draw masked.
	if ((PolyFlags & (PF_Highlighted | PF_Translucent)) == (PF_Highlighted | PF_Translucent))
	{
		PolyFlags &= ~(PF_Highlighted | PF_Translucent);
		if (!(PolyFlags & PF_Masked))
			PolyFlags |= PF_XOGL_AlphaBlend;
	}

	// Modulated polys never fog (D3D7 AdjustPolyFlags); 433 decals pass PF_Modulated|PF_RenderFog with a
	// zeroed Fog.
	if ((PolyFlags & (PF_Modulated | PF_RenderFog)) == (PF_Modulated | PF_RenderFog))
		PolyFlags &= ~PF_RenderFog;

	// Not reproduced on purpose: D3D7 routes every poly with any PF_LumosAffected bit (so every plain
	// PF_Modulated one, e.g. all actor blob shadows) through the Lumos blend, where it is invisible.
	// PF_HighShadowDetail on a mesh is not a Lumos marker either: Render applies Lumos to BSP surfaces only.
	return PolyFlags;
}
#endif

void UXOpenGLRenderDevice::SetBlend(DWORD PolyFlags)
{
	guard(UXOpenGLRenderDevice::SetBlend);
	STAT(clockFast(Stats.BlendCycles));

	// For UED selection disable any blending.
	if (HitTesting())
	{
		glBlendFunc(GL_ONE, GL_ZERO);
		return;
	}

	// Check to disable culling or other frontface if needed (or more other affecting states yet). Perhaps should add own RenderFlags if so.
	DWORD Xor = CurrentBlendPolyFlags ^ PolyFlags;
#if UNREAL_OLDUNREAL
	if (Xor & (PF_TwoSided | PF_RenderHint))
	{
		if (PolyFlags & PF_TwoSided)
			glDisable(GL_CULL_FACE);
		else
			glEnable(GL_CULL_FACE);
	}
#endif

	// Detect changes in the blending modes.
	if (Xor & (PF_Translucent | PF_Modulated | PF_Invisible | PF_AlphaBlend | PF_Occlude | PF_Highlighted | PF_RenderFog))
	{
		if (Xor&(PF_Invisible | PF_Translucent | PF_Modulated | PF_AlphaBlend | PF_Highlighted))
		{
			if (!(PolyFlags & (PF_Invisible | PF_Translucent | PF_Modulated | PF_AlphaBlend | PF_Highlighted)))
			{
				//instead of forcing permanent state changes when disabling glBend use this as default state. Also fixes some flickering due to these changes.
				// The constant blend color is (0,0,0,0), i.e. add...nothing :) That's GL's initial value and
				// nothing in this renderer ever changes it, so we don't re-set it on every switch back to opaque.
				glBlendFunc(GL_ONE, GL_CONSTANT_COLOR);
			}
			else if (PolyFlags & PF_Invisible)
			{
				glBlendFunc(GL_ZERO, GL_ONE);
			}
			else if (PolyFlags & PF_Translucent)
			{
                if (SimulateMultiPass)//( !(PolyFlags & PF_Mirrored)
                {
                    //debugf(TEXT("PolyFlags %s ActiveProgram %i"), *GetPolyFlagString(PolyFlags), ActiveProgram);
					glBlendFunc(GL_SRC_ALPHA, GL_SRC1_COLOR);
                }
                else glBlendFunc( GL_ONE, GL_ONE_MINUS_SRC_COLOR );
                /*
                else
                {
                    glBlendFunc( GL_ZERO, GL_SRC_COLOR ); //Mirrors!
                    //debugf(TEXT("Mirror"));
                }
                */
			}
			else if (PolyFlags & PF_Modulated)
			{
				glBlendFunc(GL_DST_COLOR, GL_SRC_COLOR);
			}
			else if (PolyFlags & PF_AlphaBlend)
			{
				glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			}
			else if (PolyFlags & PF_Highlighted)
			{
				glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			}
		}
		if (Xor & PF_Invisible)
		{
			if (PolyFlags & PF_Invisible)
				glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
			else
				glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		}
		if (Xor & PF_Occlude)
		{
			if (PolyFlags & PF_Occlude)
				glDepthMask(GL_TRUE);
			else
				glDepthMask(GL_FALSE);
		}
	}

	CurrentBlendPolyFlags = PolyFlags;

	STAT(unclockFast(Stats.BlendCycles));
	unguard;
}

BOOL UXOpenGLRenderDevice::WillBlendStateChange(DWORD OldPolyFlags, DWORD NewPolyFlags)
{
	DWORD Mask = PF_Translucent | PF_Modulated | PF_Invisible | PF_AlphaBlend | PF_Occlude | PF_Highlighted | PF_RenderFog | PF_Selected;
#if UNREAL_OLDUNREAL // stijn: We don't support PF_TwoSided in UT
	Mask |= PF_TwoSided | PF_RenderHint;
#endif
	return ((OldPolyFlags ^ NewPolyFlags) & Mask) ? TRUE : FALSE;
}

constexpr GLenum ModeList[] = { GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_GEQUAL, GL_NOTEQUAL, GL_ALWAYS };
BYTE UXOpenGLRenderDevice::SetZTestMode(BYTE Mode)
{
	guard(UXOpenGLRenderDevice::SetZTestMode);
	if (LastZMode == Mode || Mode > 6)
		return Mode;

	// Flush any pending render.
	auto CurrentProgram = ActiveProgram;
	SetProgram(No_Prog);
	SetProgram(CurrentProgram);

	glDepthFunc(ModeList[Mode]);
	BYTE Prev = LastZMode;
	LastZMode = Mode;
	return Prev;
	unguard;
}

// SetBlend inspired approach to handle LineFlags.
DWORD UXOpenGLRenderDevice::SetDepth(DWORD LineFlags)
{
	guard(UXOpenGLRenderDevice::SetDepth);

	// Detect change in line flags.
	DWORD Xor = CurrentLineFlags^LineFlags;
	if (Xor & LINE_DepthCued)
	{
		if (LineFlags & LINE_DepthCued)
		{
			LastZMode = ZTEST_LessEqual;
			glDepthFunc(GL_LEQUAL);
			glDepthMask(GL_TRUE);

			// Sync with SetBlend.
			CurrentBlendPolyFlags |= PF_Occlude;
		}
		else
		{
			LastZMode = ZTEST_Always;
			glDepthFunc(GL_ALWAYS);
			glDepthMask(GL_FALSE);

			// Sync with SetBlend.
			CurrentBlendPolyFlags &= ~PF_Occlude;
		}
		CurrentLineFlags = LineFlags;
	}
	return LineFlags;
	unguard;
}
