/*=============================================================================
	XOpenGlDrv.h: Unreal OpenGL support header.
	Copyright 2014-2016 Oldunreal

	Revision history:
		* Created by Smirftsch

=============================================================================*/

/*-----------------------------------------------------------------------------
	Includes.
-----------------------------------------------------------------------------*/

#ifndef _INCL_XOPENGLDRV_H_
#define _INCL_XOPENGLDRV_H_

#ifdef WIN32
#include <windows.h>
#endif
#include <cmath>
#ifndef WIN32
using std::isnan;
using std::isfinite;
#endif
#include "Engine.h"

// Engine gates, 0 on every other engine:
//  * XOGL_UE1_V400: v400's Core and render interface: UT99 v400, and Unreal 226 on v400's source.
//  * XOGL_UE1_V4XX: a UE1 v400-family engine without the OldUnreal extensions (V400, HP2 433):
//    Core/TCHAR/TArray shims, the windowing driver's GL context, gamma defaults.
//  * XOGL_HP2: Harry Potter and the Chamber of Secrets (UE1 build 433): its render-device interface
//    (5-argument DrawComplexSurface, MaxVertices, DrawTriangles) and its blend semantics (Lumos
//    cAlpha, vertex alpha, PF_Highlighted|PF_Translucent straight alpha).
// ENGINE_VERSION picks them, and the XOGL_HAS_* gates below. An engine's build can set each gate itself, name a header
// of its own in XOGL_ENGINE_HEADER for what its headers lack or call otherwise (included after them), and add methods to
// the render device with XOGL_ENGINE_METHODS.
#ifndef XOGL_UE1_V400
#if ENGINE_VERSION==400 || ENGINE_VERSION==226
#define XOGL_UE1_V400 1
#else
#define XOGL_UE1_V400 0
#endif
#endif
#if XOGL_UE1_V400 || ENGINE_VERSION==433
#define XOGL_UE1_V4XX 1
#else
#define XOGL_UE1_V4XX 0
#endif
#if ENGINE_VERSION==433
#define XOGL_HP2 1
#else
#define XOGL_HP2 0
#endif

// FTextureInfo::RenderTag counts the changes of a realtime texture.
#ifndef XOGL_HAS_RENDERTAG
#define XOGL_HAS_RENDERTAG (ENGINE_VERSION==227)
#endif
// FSurfaceInfo::EnvironmentMap and HeightMap.
#ifndef XOGL_HAS_ENVIRONMENT_MAPS
#define XOGL_HAS_ENVIRONMENT_MAPS (ENGINE_VERSION==227)
#endif
// The BSP and mesh shaders draw the environment, bump and height maps and the distance fog.
#ifndef XOGL_HAS_SURFACE_LAYERS
#define XOGL_HAS_SURFACE_LAYERS UNREAL_OLDUNREAL
#endif
// FFogSurf, and the render device's methods that take it.
#ifndef XOGL_HAS_FOGSURF
#define XOGL_HAS_FOGSURF UNREAL_OLDUNREAL
#endif
// Actors have NormalLightRadius and bZoneNormalLight, players CameraRegion.
#ifndef XOGL_HAS_NORMAL_LIGHTS
#define XOGL_HAS_NORMAL_LIGHTS !((ENGINE_VERSION>=430 && ENGINE_VERSION<1100) || XOGL_UE1_V400)
#endif

#if XOGL_UE1_V400
// UE1 v400 has no public Render.h; FSceneNode, FSurfaceInfo, FSavedPoly, FTransTexture and the other
// renderer types are in RenderPrivate.h.
#include "RenderPrivate.h"
#elif ENGINE_VERSION==227
#include "Render.h"
#elif ENGINE_VERSION==430
#include "Render.h"
#elif ENGINE_VERSION>=436 && ENGINE_VERSION<1100
#include "Render.h"
#elif ENGINE_VERSION==1100
#include "RenderPrivate.h"
// 433 has no RenderPrivate.h; its renderer header is Render.h (which also includes Core's UnStat.h).
// 433's UnRender.h is include-guarded, so the include below is harmless.
#elif XOGL_HP2
#include "Render.h"
#endif
// v400's RenderPrivate.h already includes UnRender.h, which has no include guard.
#if !XOGL_UE1_V400
#include "UnRender.h"
#endif

#ifdef XOGL_ENGINE_HEADER
#include XOGL_ENGINE_HEADER
#endif

// A texture's coordinates as its modifier changes them: XOGL_TRANSFORM_TEXELS takes them in texels, XOGL_TRANSFORM_UV in
// repeats of the texture. An engine can define XOGL_UV_MATRIX(Info, Rows, Offset) as well, the same as a matrix, two
// glm::vec4 of which Rows holds UU UV VU VV and Offset U V: BSP surfaces take it in their shader.
#ifndef XOGL_UV_TRANSFORMED
#if ENGINE_VERSION==227
#define XOGL_UV_TRANSFORMED(Info) ((Info).Modifier != nullptr)
#define XOGL_TRANSFORM_TEXELS(Info, U, V) { FLOAT UM = (Info).USize, VM = (Info).VSize; (Info).Modifier->TransformPointUV(U, V, UM, VM); }
#define XOGL_TRANSFORM_UV(Info, U, V) (Info).Modifier->TransformPoint(U, V)
#else
#define XOGL_UV_TRANSFORMED(Info) false
#define XOGL_TRANSFORM_TEXELS(Info, U, V)
#define XOGL_TRANSFORM_UV(Info, U, V)
#endif
#endif

// v400 Core has no BOOL/TRUE/FALSE, no PF_None and no NAME_DevGraphics log category. They are defined
// here, after Engine.h and RenderPrivate.h, so UBOOL, the PF_ flags and EName are visible.
// HP2 433 lacks the same names.
#if XOGL_UE1_V4XX
typedef UBOOL BOOL;
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef PF_None
#define PF_None 0
#endif
#ifndef NAME_DevGraphics
#define NAME_DevGraphics NAME_Init
#endif
#endif

#if !defined(SDL2BUILD) && !defined(SDL3BUILD)
# ifdef __LINUX__
#  define SDLBUILD  1
#  define SDL2BUILD 1
#  define SDL3BUILD 0
# elif MACOSX
#  define SDLBUILD  1
#  define SDL2BUILD 0
#  define SDL3BUILD 1
# elif defined(__EMSCRIPTEN__)
#  define SDLBUILD  1
#  define SDL2BUILD 0
#  define SDL3BUILD 1
# endif
#endif

//#define AUTO_INITIALIZE_REGISTRANTS_OPENGLDRV UXOpenGLRenderDevice::StaticClass();
extern "C" { void autoInitializeRegistrantsXOpenGLDrv(void); }
#define AUTO_INITIALIZE_REGISTRANTS_XOPENGLDRV autoInitializeRegistrantsXOpenGLDrv();

#endif
/*-----------------------------------------------------------------------------
	The End.
-----------------------------------------------------------------------------*/
