/*
 ----------------------------------------------------------------------------------------
  ogl_draw.c : rendering of the OpenGL 3.3 driver.

  The Direct3D 6 driver draws pre-transformed vertices (GLI_tdstTLVertex: screen x, y, z,
  rhw, colour, specular with the fog factor in its alpha, u, v) as triangle and line lists,
  under a few render and texture-stage states. Its device-independent files (the clip
  pipeline, the render-state helpers, the opaque texture selection) reach the device only
  through GLI_DRV_M_SetRenderState, _SetTextureStageState, _SetTexture and _DrawPrimitive
  (GliDX6vf_State.h). This file is the GL branch of those four: it keeps the states as the
  device does, and maps them to GL state and to one shader program when a list is drawn.

  State mapping (the states the Direct3D 6 driver sets):
    ZENABLE / ZWRITEENABLE / ZFUNC          depth test, depth mask, depth function
    ALPHABLENDENABLE / SRCBLEND / DESTBLEND blending
    ALPHATESTENABLE / ALPHAFUNC / ALPHAREF  discard in the fragment shader
    COLORKEYENABLE                          discard of key texels (alpha 0, see ogl_tex.c)
    FOGENABLE / FOGCOLOR                    vertex fog: specular alpha mixes the fog colour
    COLOROP / ALPHAOP (stage 0)             SELECTARG1 (texture), MODULATE (texture * diffuse)
    ADDRESSU / ADDRESSV                     wrap modes of the bound texture
    CULLMODE (none), DITHERENABLE, SPECULARENABLE (off), filters (linear): fixed

  The hardware branch's resident elements (ogl_hw.c) are drawn here too, under the same
  states, by a second program (GLI_HwElement.vert with the same fragment shader; with
  per-pixel lighting on, a third: GLI_HwElement.vert and .frag built with GLI_HW_PIXEL): their
  per-draw data goes into a ring buffer, its header read as a uniform block and its points
  and lights as a texture buffer. The element draws are kept back, their data staged, until
  the next draw of the PC branch or the end of the frame: one upload for all of them (an upload
  per draw cost about 1 ms per frame on an Intel UHD 620). The element draws add culling, the clip window as a
  scissor and the near plane as a clip distance; every draw of the PC branch selects its own
  program again, which turns them off.
 ----------------------------------------------------------------------------------------
 */
#include "GliGL3vf/GliGL3vf.h"
#include "GliDX6vf/GLI_DX6Constants.h"
#include "GliDX6vf/GLI_HwShared.h"

#if defined(PS4)
#include "PS4/ps4_platform.h"
#include <math.h>
#define SDL_Log(...)                PS4_fn_vLog(__VA_ARGS__)
#define SDL_LogError(cat, ...)      PS4_fn_vLogError(__VA_ARGS__)
#define SDL_SetError(...)           PS4_fn_vSetLastError(__VA_ARGS__)
#define SDL_GetError()              PS4_fn_szGetLastError()
#define SDL_ceilf(x)                ceilf(x)
#else
#include <SDL3/SDL.h>
#endif /* PS4 */
#include "PRF.h"
#include <stdarg.h>
#include <string.h>

GLI_tdstGLFunctions GLI_g_stGL;

#define M_GL(Name)  (GLI_g_stGL.p_fn_##Name)

/* Render states kept as the device keeps them, by state number */
#define C_lNbRenderStates   0x100
#define C_lNbStageStates    0x20

#define C_lAttribPosition   0
#define C_lAttribColor      1
#define C_lAttribSpecular   2
#define C_lAttribUV         3

static DWORD gs_a_ulRenderState[C_lNbRenderStates];
static DWORD gs_a_ulStageState[C_lNbStageStates];
static GLI_tdstGLTexture *gs_p_stTexture = NULL;

static GLuint gs_uiProgram = 0;         /* the PC branch's (gs_stTLProgram's), 0: no renderer */
static GLuint gs_uiVertexArray = 0;
static GLuint gs_uiVertexBuffer = 0;
static GLuint gs_uiBitmapTexture = 0;
#if defined(PS4)
static long gs_lPS4BitmapPotW = 0;
static long gs_lPS4BitmapPotH = 0;
static long gs_lPS4BitmapSrcW = 0;
static long gs_lPS4BitmapSrcH = 0;
#endif /* PS4 */
/* the size of the bitmap the bitmap texture holds (0: none) */
static long gs_lBitmapWidth = 0;
static long gs_lBitmapHeight = 0;

/* a shader program and its uniforms' locations (the fragment shader's are the same names in
   both programs) */
typedef struct GLI_tdstGLProgram_
{
    GLuint  uiProgram;              /* 0: none */
    GLint   iUScreenSize;
    GLint   iUTexture;
    GLint   iUHasTexture;
    GLint   iUAlphaFormat;
    GLint   iUColorOp;
    GLint   iUAlphaOp;
    GLint   iUColorKey;
    GLint   iUAlphaTest;
    GLint   iUAlphaRef;
    GLint   iUFog;
    GLint   iUFogColor;
} GLI_tdstGLProgram;

static GLI_tdstGLProgram gs_stTLProgram;    /* the PC branch's pre-transformed vertices */
static GLI_tdstGLProgram gs_stHwProgram;    /* the resident elements (ogl_hw.c) */
static GLI_tdstGLProgram gs_stHwPixelProgram;   /* the same, lit per pixel */
static GLI_tdstGLProgram *gs_p_stProgram = &gs_stTLProgram;     /* the one in use */

/* the resident elements' draws: their vertex array, the ring of per-draw data */
#define C_lAttribHwPosition 0
#define C_lAttribHwNormal   1
#define C_lAttribHwUV       2
#define C_lAttribHwTangent  3
#define C_lAttribHwPoint    4
#define C_lAttribHwEndPosition  5   /* a morph's end element (GLI_GL3_DRV_xSendElementMorphTriangles) */
#define C_lAttribHwEndNormal    6
#define C_lHwPointsUnit     1           /* the texture unit of the points (the texture's is 0) */
#define C_lHwPoints4Unit    2           /* the same words four at a time */
#define C_ulHwRingSize      0x400000u   /* 4 MB, begun anew (orphaned) when full */
/* the engine's quality of per-pixel lighting (GLD_PC_C_lQualityPixelLighting, as the Vulkan driver): 1, the resident elements lit per pixel */
static GLuint gs_uiHwVertexArray = 0;
static GLuint gs_uiHwRing = 0;
static GLuint gs_uiHwPoints = 0;        /* the ring as a texture buffer of 32-bit words */
static GLuint gs_uiHwPoints4 = 0;       /* the ring as one of 16-byte texels (the lights' fetches) */
static GLsizeiptr gs_ulHwRingSize = 0;
static GLsizeiptr gs_ulHwRingUsed = 0;
static GLint gs_iHwRingAlign = 256;     /* GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT */

/* the drawn actors' shadow map: the element draws flagged casters drawn from above into a
   depth texture at the flush, before the frame's draws (GLI_fn_vFlushDraws) */
#define C_lShadowMapSize    GLI_C_lHwShadowMapSize
#define C_lShadowMapUnit    3           /* the texture unit the elements' shaders read it from */
static long gs_bShadowed = 0;           /* the elements' programs read the map (u_Shadowed) */
/* the squares of the map (view x, y) the casters' shadows can fall in (GLI_fn_lHwAddShadowRect);
   the points outside every one read no texel of the map */
static float gs_a4_xShadowRect[GLI_C_lHwNbShadowRects][4];  /* x min, y min, x max, y max */
static long gs_lNbShadowRects = 0;
static GLI_tdstGLProgram gs_stHwShadowProgram;
static GLint gs_iUShadow = -1;          /* the program's u_Shadow */
static GLint gs_iUShadowAlphaRef = -1;  /* its u_AlphaRef (GLI_HwShadow.frag) */
static GLuint gs_uiShadowFramebuffer = 0;
static GLuint gs_uiShadowMap = 0;       /* the depth texture */
static long gs_bShadowMapFailed = 0;    /* the target could not be made: no map */
static float gs_a16_xShadow[16];        /* GLI_GL3_fn_vSetShadowView */
/* the moving lights' shadow maps (GLI_GL3_fn_vSetPointShadows): a depth cube each, the distance
   over the far radius, read per pixel (GLI_HwLight.glsl, GLI_HW_POINT_SHADOW) */
#define C_lPointShadowSize  256         /* a face's texels */
#define C_lPointShadowUnit  4           /* the first's texture unit, the next one's beside */
static float gs_a_a4_xPointShadow[GLI_C_lHwNbPointShadows][4];
static float gs_a_xPointShadowNear[GLI_C_lHwNbPointShadows];
static GLuint gs_a_uiPointShadowMap[GLI_C_lHwNbPointShadows];
static GLuint gs_uiPointShadowFramebuffer = 0;
static long gs_bPointShadowFailed = 0;
static long gs_bPointShadowed = 0;      /* the per-pixel program reads a map */
static GLint gs_iUShadowCube = -1;      /* the shadow program's u_Cube, u_PointLight, u_PointNear */
static GLint gs_iUShadowPointLight = -1;
static GLint gs_iUShadowPointNear = -1;

/* Size of the screen the engine draws in (the client rect), the coordinate space of the
   vertices; the drawable may be larger (high-DPI): the viewport scales */
static float gs_xScreenWidth = 640.0f;
static float gs_xScreenHeight = 480.0f;
static long gs_lDrawableWidth = 640;
static long gs_lDrawableHeight = 480;

/* the tone map (GLD_PC_C_lQualityToneMap, as the Vulkan driver): the
   frame drawn into a floating-point picture of the drawable's size, which keeps what additive
   blending puts above white, brought into the window's range before the swap by the Vulkan
   driver's curve (GLI_fn_vToneMap); gs_uiTargetFramebuffer 0: the window is the target */
#define C_lToneMapUnit      6           /* the picture's texture unit in the pass */
static GLI_tdstGLProgram gs_stToneMapProgram;
static GLuint gs_uiToneMapVertexArray = 0;  /* none: the triangle comes from the vertex index */
static GLuint gs_uiTargetFramebuffer = 0;
static GLuint gs_uiTargetColor = 0;
static GLuint gs_uiTargetDepth = 0;
static long gs_lTargetWidth = 0;
static long gs_lTargetHeight = 0;
static long gs_bTargetFailed = 0;       /* GL cannot draw into it: the window, not asked again */
/* the bloom (GLD_PC_C_lQualityBloom, with the tone map): what the frame drew above white drawn
   into an image of half the picture's size (GLI_Bloom.frag), its mips made by GL, all added
   back blurred by the tone map (GLI_ToneMap.frag with GLI_BLOOM) */
#define C_lBloomUnit        7           /* the image's texture unit in the tone map pass */
#define C_lNbBloomLevels    6           /* GLI_ToneMap.glsl's */
static GLI_tdstGLProgram gs_stBloomProgram;
static GLI_tdstGLProgram gs_stToneMapBloomProgram;
static GLuint gs_uiBloomFramebuffer = 0;
static GLuint gs_uiBloomImage = 0;
static long gs_lBloomWidth = 0;
static long gs_lBloomHeight = 0;
static long gs_bBloomFailed = 0;

#if defined(USE_PROFILER)
/* draws and vertices of the frame, plotted at each flip (GLI_GL3_fn_vSwapBuffers) */
static long gs_lNbDraws = 0;
static long gs_lNbVertices = 0;

/* GPU time of a frame: a time-elapsed query from flip to flip, read back some frames later */
#define GL_TIME_ELAPSED             0x88BF
#define GL_QUERY_RESULT             0x8866
#define GL_QUERY_RESULT_AVAILABLE   0x8867
#define C_lNbGPUQueries             4
typedef void (GLI_GL_CALL *tdfn_vGenQueries)(GLsizei n, GLuint *ids);
typedef void (GLI_GL_CALL *tdfn_vBeginQuery)(GLenum target, GLuint id);
typedef void (GLI_GL_CALL *tdfn_vEndQuery)(GLenum target);
typedef void (GLI_GL_CALL *tdfn_vGetQueryObjectuiv)(GLuint id, GLenum name, GLuint *params);
static tdfn_vGenQueries        gs_p_fn_vGenQueries = NULL;
static tdfn_vBeginQuery        gs_p_fn_vBeginQuery = NULL;
static tdfn_vEndQuery          gs_p_fn_vEndQuery = NULL;
static tdfn_vGetQueryObjectuiv gs_p_fn_vGetQueryObjectuiv = NULL;
static GLuint gs_a_uiGPUQuery[C_lNbGPUQueries];
static long   gs_lGPUQueryNext = -1;            /* -1: not started */
static long   gs_lGPUQueryPending = 0;

void GLI_fn_vProfileFrame(void)
{
    PRF_fn_vSetIndependantVariableName(0, "GL draws");
    PRF_fn_vSetIndependantVariableName(1, "GL vertices");
    PRF_fn_vSetIndependantVariableName(2, "GPU ms");
    PRF_fn_vSetIndependantVariable(0, gs_lNbDraws);
    PRF_fn_vSetIndependantVariable(1, gs_lNbVertices);
    gs_lNbDraws = 0;
    gs_lNbVertices = 0;

    if ( gs_lGPUQueryNext < 0 )
    {
        *(SDL_FunctionPointer *)&gs_p_fn_vGenQueries = SDL_GL_GetProcAddress("glGenQueries");
        *(SDL_FunctionPointer *)&gs_p_fn_vBeginQuery = SDL_GL_GetProcAddress("glBeginQuery");
        *(SDL_FunctionPointer *)&gs_p_fn_vEndQuery = SDL_GL_GetProcAddress("glEndQuery");
        *(SDL_FunctionPointer *)&gs_p_fn_vGetQueryObjectuiv = SDL_GL_GetProcAddress("glGetQueryObjectuiv");
        if ( !gs_p_fn_vGenQueries || !gs_p_fn_vBeginQuery || !gs_p_fn_vEndQuery || !gs_p_fn_vGetQueryObjectuiv )
        {
            return;
        }
        gs_p_fn_vGenQueries(C_lNbGPUQueries, gs_a_uiGPUQuery);
        gs_lGPUQueryNext = 0;
    }
    else
    {
        gs_p_fn_vEndQuery(GL_TIME_ELAPSED);
        gs_lGPUQueryPending++;
    }
    /* the oldest query, once the ring is full (its result is then available or nearly) */
    if ( gs_lGPUQueryPending >= C_lNbGPUQueries - 1 )
    {
        GLuint uiNs = 0;
        long lOldest = (gs_lGPUQueryNext + C_lNbGPUQueries - gs_lGPUQueryPending) % C_lNbGPUQueries;

        gs_p_fn_vGetQueryObjectuiv(gs_a_uiGPUQuery[lOldest], GL_QUERY_RESULT, &uiNs);
        PRF_fn_vSetIndependantVariable(2, (long)(uiNs / 1000));    /* in microseconds */
        gs_lGPUQueryPending--;
    }
    gs_p_fn_vBeginQuery(GL_TIME_ELAPSED, gs_a_uiGPUQuery[gs_lGPUQueryNext]);
    gs_lGPUQueryNext = (gs_lGPUQueryNext + 1) % C_lNbGPUQueries;
}
#endif /* USE_PROFILER */

/* Fewer GL calls per frame. The device layer above sends a few dozen
   small lists per frame, each with the full state set again; drawing each as it comes costs a
   buffer store and a dozen state calls per list. Here:
   - the lists are kept back: their vertices go into one array, each with the device states
     they are drawn under (a list under the same states and primitive type as the one before
     extends that draw). Every call that touches GL outside the lists (clear, bitmap, textures,
     viewport, flip) and a full array draw them first, in their order: one buffer store, then
     the draws. Same triangles in the same order under the same states: the picture is the one
     of the separate draws.
   - state cache: the GL states and uniforms last applied; only the ones that differ are set. */
#define C_lFrameVertices    0x10000     /* vertices kept back (2 MB) */
#define C_lNbFrameDraws     0x400       /* draws kept back */

/* the device states a draw is made under (the ones fn_vApplyStates reads) */
typedef struct GLI_tdstGLDraw_
{
    DWORD   ulZEnable, ulZFunc, ulZWriteEnable;
    DWORD   ulAlphaBlendEnable, ulSrcBlend, ulDestBlend;
    DWORD   ulAlphaTestEnable, ulAlphaFunc, ulAlphaRef;
    DWORD   ulFogEnable, ulFogColor, ulColorKeyEnable;
    DWORD   ulColorOp, ulAlphaOp, ulAddressU, ulAddressV;
    GLI_tdstGLTexture *p_stTexture;
    DWORD   ulType;                     /* primitive type */
    long    lFirst;                     /* first vertex in the array */
    long    lCount;                     /* vertices */
} GLI_tdstGLDraw;

static GLI_tdstTLVertex gs_a_stFrameVertex[C_lFrameVertices];
static GLI_tdstGLDraw   gs_a_stFrameDraw[C_lNbFrameDraws];
static long gs_lNbFrameVertices = 0;
static long gs_lNbFrameDraws = 0;
static long gs_bStatesChanged = 1;      /* a device state changed since the last draw kept */

typedef struct GLI_tdstGLStateCache_
{
    long      bValid;                   /* 0: GL state unknown, everything is set again */
    GLboolean bDepthTest;
    GLenum    eDepthFunc;
    GLboolean bDepthMask;
    GLboolean bBlend;
    GLenum    eBlendSrc;
    GLenum    eBlendDst;
    GLint     iAlphaTest;
    GLfloat   xAlphaRef;
    GLint     iColorOp;
    GLint     iAlphaOp;
    GLint     iFog;
    DWORD     ulFogColor;
    GLuint    uiTexture;
    GLint     iHasTexture;
    GLint     iAlphaFormat;
    GLint     iColorKey;
} GLI_tdstGLStateCache;

static GLI_tdstGLStateCache gs_stCache;

static void fn_vApplyStates(const GLI_tdstGLDraw *p_stDraw);

/* an element draw kept back (GLI_GL3_fn_bDrawHwElement), drawn by fn_vFlushHwDraws */
typedef struct GLI_tdstGLHwDraw_
{
    GLI_tdstGLDraw     stStates;            /* the device states it is drawn under */
    GLI_tdstGLProgram *p_stProgram;
    GLuint             uiBuffer;            /* the element's vertices and indices */
    GLintptr           ulVertexOffset;
    GLuint             uiEndBuffer;         /* a morph's end element's vertices (0: not a morph) */
    GLintptr           ulEndVertexOffset;
    GLintptr           ulIndexOffset;
    long               lNbIndices;
    GLintptr           ulDataOffset;        /* its data in the ring */
    GLsizeiptr         ulHeaderBytes;
    long               lCull;
    GLint              a4_iScissor[4];      /* x, y, width, height */
    long               bCaster;             /* a drawn actor's: casts the actors' shadow */
    float              a4_xSphere[4];       /* its bounding sphere, object space */
    GLuint             uiCutTexture;        /* a cut-out's texture (0: it casts whole) */
    float              xCutAlphaRef;        /* the alpha its texels cast from */
    long               lFrameDraw;          /* the PC branch's draws kept back before it */
} GLI_tdstGLHwDraw;

#define C_lNbHwDraws        0x400           /* element draws kept back */
static GLI_tdstGLHwDraw gs_a_stHwDraw[C_lNbHwDraws];
static unsigned char gs_a_ucPointShadowFaces[C_lNbHwDraws];    /* per draw, the faces a moving light's map shows it in */
static long gs_lNbHwDraws = 0;
static uint32_t gs_a_ulHwStage[C_ulHwRingSize / 4];     /* the ring's words, staged */
static GLsizeiptr gs_ulHwStageFirst = 0;    /* the first staged byte, up to gs_ulHwRingUsed */

/* the GL states the element draws set (fn_vDrawHwDraw), as the last one left them */
typedef struct GLI_tdstGLHwBound_
{
    GLI_tdstGLProgram *p_stProgram;
    GLuint             uiBuffer;
    long               lCull;
    GLint              a4_iScissor[4];
    long               lMorph;              /* the end element's vertex attributes: 1 on, 0 off, -1 unknown */
} GLI_tdstGLHwBound;

static void fn_vResetHwBound(GLI_tdstGLHwBound *p_stBound);
#if defined(PS4)
static void fn_vBindTLVertexAttribs(void);
#endif /* PS4 */
static void fn_vDrawShadowMap(void);
static void fn_vDrawPointShadows(void);
static void fn_vDrawIntoShadow(const struct GLI_tdstGLHwDraw_ *p_stHwDraw, GLuint *p_uiBuffer, GLuint *p_uiCutTexture);
static void fn_vSetShadowed(long bShadowed, const float *a16_xShadow);
static void fn_vUploadHwDraws(void);
static void fn_vDrawHwDraw(const GLI_tdstGLHwDraw *p_stHwDraw, GLI_tdstGLHwBound *p_stBound);

/* the program the next draw takes, with its vertex array; the PC branch's turns the element
   draws' own states off */
static void fn_vSelectProgram(GLI_tdstGLProgram *p_stProgram)
{
    if ( p_stProgram == gs_p_stProgram )
    {
        return;
    }
    M_GL(UseProgram)(p_stProgram->uiProgram);
    if ( p_stProgram != &gs_stTLProgram )
    {
        M_GL(BindVertexArray)(gs_uiHwVertexArray);
#if !defined(PS4)
        M_GL(Enable)(GL_CLIP_DISTANCE0);
#endif
        M_GL(Enable)(GL_SCISSOR_TEST);
    }
    else
    {
        M_GL(Disable)(GL_CULL_FACE);
#if !defined(PS4)
        M_GL(Disable)(GL_CLIP_DISTANCE0);
#endif
        M_GL(Disable)(GL_SCISSOR_TEST);
#if defined(PS4)
        if ( !GLI_g_bPS4ES2Mode && gs_uiVertexArray != 0 )
        {
            M_GL(BindVertexArray)(gs_uiVertexArray);
        }
#else
        M_GL(BindVertexArray)(gs_uiVertexArray);
#endif
        M_GL(BindBuffer)(GL_ARRAY_BUFFER, gs_uiVertexBuffer);
    }
    gs_p_stProgram = p_stProgram;
    gs_stCache.bValid = 0;          /* the uniforms are the program's own */
}

/*
 ----------------------------------------------------------------------------------------
  Description : the draws kept back, in the order they came: the PC branch's vertices in one
                upload and the element draws' staged data in another, then each draw
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_fn_vFlushDraws(long bInvalidate)
{
    GLI_tdstGLHwBound stBound;
    long i;
    long j = 0;

    if ( (gs_lNbFrameDraws != 0 || gs_lNbHwDraws != 0) && gs_uiProgram != 0 )
    {
        PRF_fn_vStartChrono(PRF_C_ulFctDrvDraw, PRF_C_pvMisc);
        if ( gs_lNbFrameDraws != 0 )
        {
            fn_vSelectProgram(&gs_stTLProgram);
            /* a new store with the frame's vertices (the driver keeps the old one for the GPU) */
            M_GL(BufferData)(GL_ARRAY_BUFFER, (GLsizeiptr)(gs_lNbFrameVertices * sizeof(GLI_tdstTLVertex)),
                             gs_a_stFrameVertex, GL_STREAM_DRAW);
#if defined(PS4)
            if ( GLI_g_bPS4ES2Mode )
            {
                fn_vBindTLVertexAttribs();
            }
#endif
        }
        fn_vUploadHwDraws();
        fn_vDrawShadowMap();
        fn_vDrawPointShadows();
        fn_vResetHwBound(&stBound);
        for ( i = 0 ; i <= gs_lNbFrameDraws ; i++ )
        {
            GLI_tdstGLDraw *p_stDraw;

            /* the element draws kept back before this one */
            for ( ; j < gs_lNbHwDraws && gs_a_stHwDraw[j].lFrameDraw <= i ; j++ )
            {
                fn_vDrawHwDraw(&gs_a_stHwDraw[j], &stBound);
            }
            if ( i == gs_lNbFrameDraws )
            {
                break;
            }
            if ( stBound.p_stProgram != NULL )
            {
                fn_vResetHwBound(&stBound);     /* the PC branch's program turns their states off */
            }
            p_stDraw = &gs_a_stFrameDraw[i];
            fn_vSelectProgram(&gs_stTLProgram);
            fn_vApplyStates(p_stDraw);
            M_GL(DrawArrays)(p_stDraw->ulType == GLI_D3DPT_LINELIST ? GL_LINES : GL_TRIANGLES,
                             (GLint)p_stDraw->lFirst, (GLsizei)p_stDraw->lCount);
#if defined(USE_PROFILER)
            gs_lNbDraws++;
            gs_lNbVertices += p_stDraw->lCount;
#endif /* USE_PROFILER */
        }
        PRF_fn_vStopChrono(PRF_C_ulFctDrvDraw, PRF_C_pvMisc);
    }
    gs_lNbFrameVertices = 0;
    gs_lNbFrameDraws = 0;
    gs_lNbHwDraws = 0;
    gs_bStatesChanged = 1;
    if ( bInvalidate )
    {
        gs_stCache.bValid = 0;
    }
}

/* The shaders (GliGL3vf.dll/shaders, shared by the GL drivers): gs_szTLVertexShader,
   gs_szTLFragmentShader, without #version: this driver passes its own first */
#include "GliGL3vf/GLI_Shaders.h"

#if defined(PS4)
static const char gs_szGLSLVersion[] =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n";

/* GLSL ES 1.00 (#version 100) TLVertex shaders for PS4 OpenGL ES 2.0 Piglet/Shacc */
static const char gs_szPS4ES2TLVertexShader[] =
    "#version 100\n"
    "precision highp float;\n"
    "attribute vec4 a_Position;\n"
    "attribute vec4 a_Color;\n"
    "attribute vec4 a_Specular;\n"
    "attribute vec2 a_UV;\n"
    "uniform vec2 u_ScreenSize;\n"
    "varying vec4 v_Color;\n"
    "varying vec2 v_UV;\n"
    "varying float v_Fog;\n"
    "void main()\n"
    "{\n"
    "    float w = 1.0 / a_Position.w;\n"
    "    vec2 ndc = vec2((a_Position.x + 0.5) / u_ScreenSize.x * 2.0 - 1.0,\n"
    "                    1.0 - (a_Position.y + 0.5) / u_ScreenSize.y * 2.0);\n"
    "    gl_Position = vec4(ndc * w, (a_Position.z * 2.0 - 1.0) * w, w);\n"
    "    v_Color = a_Color.zyxw;\n"
    "    v_UV = a_UV;\n"
    "    v_Fog = a_Specular.w;\n"
    "}\n";

static const char gs_szPS4ES2TLFragmentShader[] =
    "#version 100\n"
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "varying vec4 v_Color;\n"
    "varying vec2 v_UV;\n"
    "varying float v_Fog;\n"
    "uniform sampler2D u_Texture;\n"
    "uniform int u_HasTexture;\n"
    "uniform int u_AlphaFormat;\n"
    "uniform int u_ColorOp;\n"
    "uniform int u_AlphaOp;\n"
    "uniform int u_ColorKey;\n"
    "uniform int u_AlphaTest;\n"
    "uniform float u_AlphaRef;\n"
    "uniform int u_Fog;\n"
    "uniform vec4 u_FogColor;\n"
    "void main()\n"
    "{\n"
    "    vec4 t;\n"
    "    vec4 c = v_Color;\n"
    "    if (u_HasTexture != 0) {\n"
    "        t = texture2D(u_Texture, v_UV);\n"
    "        if (u_ColorKey != 0 && t.a < 0.5 / 255.0) discard;\n"
    "        if (u_AlphaFormat == 0) t.a = 1.0;\n"
    "        if (u_ColorOp == 2) c.rgb = t.rgb;\n"
    "        else if (u_ColorOp == 4) c.rgb = t.rgb * v_Color.rgb;\n"
    "        if (u_AlphaOp == 2) c.a = t.a;\n"
    "        else if (u_AlphaOp == 4) c.a = t.a * v_Color.a;\n"
    "    }\n"
    "    if (u_AlphaTest != 0 && c.a < u_AlphaRef) discard;\n"
    "    if (u_Fog != 0) c.rgb = mix(u_FogColor.rgb, c.rgb, v_Fog);\n"
    "    gl_FragColor = c;\n"
    "}\n";

typedef void   (GLI_GL_CALL *tdfn_PS4DrawBuffers)(GLsizei n, const GLenum *bufs);
static tdfn_PS4DrawBuffers gs_p_fn_PS4DrawBuffers = NULL;

static void GLI_GL_CALL fn_vPS4ClearDepth(GLdouble d)
{
    glClearDepthf((GLfloat)d);
}

static void GLI_GL_CALL fn_vPS4DrawBuffer(GLenum buf)
{
    if ( gs_p_fn_PS4DrawBuffers != NULL )
    {
        GLenum eBuf = buf;
        gs_p_fn_PS4DrawBuffers(1, &eBuf);
    }
}

static void GLI_GL_CALL fn_vPS4TexBufferStub(GLenum target, GLenum ifmt, GLuint buffer)
{
    (void)target;
    (void)ifmt;
    (void)buffer;
}

static GLint gs_iPS4AttribPosition = C_lAttribPosition;
static GLint gs_iPS4AttribColor    = C_lAttribColor;
static GLint gs_iPS4AttribSpecular = C_lAttribSpecular;
static GLint gs_iPS4AttribUV       = C_lAttribUV;

static void fn_vBindTLVertexAttribs(void)
{
    M_GL(BindBuffer)(GL_ARRAY_BUFFER, gs_uiVertexBuffer);
    if ( gs_iPS4AttribPosition >= 0 )
    {
        M_GL(VertexAttribPointer)((GLuint)gs_iPS4AttribPosition, 4, GL_FLOAT, GL_FALSE, sizeof(GLI_tdstTLVertex),
                                  (const void *)offsetof(GLI_tdstTLVertex, sx));
        M_GL(EnableVertexAttribArray)((GLuint)gs_iPS4AttribPosition);
    }
    if ( gs_iPS4AttribColor >= 0 )
    {
        M_GL(VertexAttribPointer)((GLuint)gs_iPS4AttribColor, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GLI_tdstTLVertex),
                                  (const void *)offsetof(GLI_tdstTLVertex, color));
        M_GL(EnableVertexAttribArray)((GLuint)gs_iPS4AttribColor);
    }
    if ( gs_iPS4AttribSpecular >= 0 )
    {
        M_GL(VertexAttribPointer)((GLuint)gs_iPS4AttribSpecular, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GLI_tdstTLVertex),
                                  (const void *)offsetof(GLI_tdstTLVertex, specular));
        M_GL(EnableVertexAttribArray)((GLuint)gs_iPS4AttribSpecular);
    }
    if ( gs_iPS4AttribUV >= 0 )
    {
        M_GL(VertexAttribPointer)((GLuint)gs_iPS4AttribUV, 2, GL_FLOAT, GL_FALSE, sizeof(GLI_tdstTLVertex),
                                  (const void *)offsetof(GLI_tdstTLVertex, tu));
        M_GL(EnableVertexAttribArray)((GLuint)gs_iPS4AttribUV);
    }
}

static GLuint fn_uiCompileRawShader(GLenum eType, const char *szFullSource)
{
    GLuint uiShader;
    GLint  iStatus = 0;
    char   szLog[512];

    uiShader = M_GL(CreateShader)(eType);
    M_GL(ShaderSource)(uiShader, 1, &szFullSource, NULL);
    M_GL(CompileShader)(uiShader);
    M_GL(GetShaderiv)(uiShader, GL_COMPILE_STATUS, &iStatus);
    if ( !iStatus )
    {
        M_GL(GetShaderInfoLog)(uiShader, sizeof(szLog), NULL, szLog);
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliGL3 ES2 shader: %s", szLog);
        M_GL(DeleteShader)(uiShader);
        return 0;
    }
    return uiShader;
}

/* PS4 Piglet GLES 2.0 call thunks:
   IMPORTANT — On PS4, libScePigletv2VSH.sprx is NOT loaded at process launch (it is loaded
   later via sceKernelLoadStartModule). Taking the address of a gl* symbol directly creates
   an eager R_AMD64_GLOB_DAT relocation in .rela.dyn, causing an instant CE-34878-0 crash
   before main() executes. Calling gl*() inside local static thunks emits only lazy
   R_AMD64_JUMP_SLOT PLT entries resolved AFTER Piglet is loaded. */
static void GLI_GL_CALL fn_ps4_Viewport(GLint x, GLint y, GLsizei w, GLsizei h) { glViewport(x, y, w, h); }
static void GLI_GL_CALL fn_ps4_Scissor(GLint x, GLint y, GLsizei w, GLsizei h) { glScissor(x, y, w, h); }
static void GLI_GL_CALL fn_ps4_Enable(GLenum cap) { glEnable(cap); }
static void GLI_GL_CALL fn_ps4_Disable(GLenum cap) { glDisable(cap); }
static void GLI_GL_CALL fn_ps4_ClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { glClearColor(r, g, b, a); }
static void GLI_GL_CALL fn_ps4_Clear(GLbitfield mask) { glClear(mask); }
static void GLI_GL_CALL fn_ps4_Finish(void) { glFinish(); }
static void GLI_GL_CALL fn_ps4_DepthFunc(GLenum func) { glDepthFunc(func); }
static void GLI_GL_CALL fn_ps4_DepthMask(GLboolean flag) { glDepthMask(flag); }
static void GLI_GL_CALL fn_ps4_BlendFunc(GLenum s, GLenum d) { glBlendFunc(s, d); }
static void GLI_GL_CALL fn_ps4_PixelStorei(GLenum name, GLint param) { glPixelStorei(name, param); }
static void GLI_GL_CALL fn_ps4_GetIntegerv(GLenum name, GLint *data) { glGetIntegerv(name, data); }
static const GLubyte *GLI_GL_CALL fn_ps4_GetString(GLenum name) { return glGetString(name); }
static GLenum GLI_GL_CALL fn_ps4_GetError(void) { return glGetError(); }
static void GLI_GL_CALL fn_ps4_GenTextures(GLsizei n, GLuint *names) { glGenTextures(n, names); }
static void GLI_GL_CALL fn_ps4_DeleteTextures(GLsizei n, const GLuint *names) { glDeleteTextures(n, names); }
static void GLI_GL_CALL fn_ps4_BindTexture(GLenum target, GLuint name) { glBindTexture(target, name); }
static void GLI_GL_CALL fn_ps4_TexImage2D(GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt, GLenum type, const void *data) { glTexImage2D(target, level, ifmt, w, h, border, fmt, type, data); }
static void GLI_GL_CALL fn_ps4_TexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *data) { glTexSubImage2D(target, level, x, y, w, h, fmt, type, data); }
static void GLI_GL_CALL fn_ps4_TexParameteri(GLenum target, GLenum name, GLint param) { glTexParameteri(target, name, param); }
static void GLI_GL_CALL fn_ps4_ActiveTexture(GLenum unit) { glActiveTexture(unit); }
static GLuint GLI_GL_CALL fn_ps4_CreateShader(GLenum type) { return glCreateShader(type); }
static void GLI_GL_CALL fn_ps4_ShaderSource(GLuint s, GLsizei n, const GLchar *const *src, const GLint *len) { glShaderSource(s, n, src, len); }
static void GLI_GL_CALL fn_ps4_CompileShader(GLuint s) { glCompileShader(s); }
static void GLI_GL_CALL fn_ps4_GetShaderiv(GLuint s, GLenum name, GLint *param) { glGetShaderiv(s, name, param); }
static void GLI_GL_CALL fn_ps4_GetShaderInfoLog(GLuint s, GLsizei max, GLsizei *len, GLchar *log) { glGetShaderInfoLog(s, max, len, log); }
static void GLI_GL_CALL fn_ps4_DeleteShader(GLuint s) { glDeleteShader(s); }
static GLuint GLI_GL_CALL fn_ps4_CreateProgram(void) { return glCreateProgram(); }
static void GLI_GL_CALL fn_ps4_AttachShader(GLuint p, GLuint s) { glAttachShader(p, s); }
static void GLI_GL_CALL fn_ps4_BindAttribLocation(GLuint p, GLuint index, const GLchar *name) { glBindAttribLocation(p, index, name); }
static void GLI_GL_CALL fn_ps4_LinkProgram(GLuint p) { glLinkProgram(p); }
static void GLI_GL_CALL fn_ps4_GetProgramiv(GLuint p, GLenum name, GLint *param) { glGetProgramiv(p, name, param); }
static void GLI_GL_CALL fn_ps4_GetProgramInfoLog(GLuint p, GLsizei max, GLsizei *len, GLchar *log) { glGetProgramInfoLog(p, max, len, log); }
static void GLI_GL_CALL fn_ps4_DeleteProgram(GLuint p) { glDeleteProgram(p); }
static void GLI_GL_CALL fn_ps4_UseProgram(GLuint p) { glUseProgram(p); }
static GLint GLI_GL_CALL fn_ps4_GetUniformLocation(GLuint p, const GLchar *name) { return glGetUniformLocation(p, name); }
static void GLI_GL_CALL fn_ps4_Uniform1i(GLint loc, GLint v) { glUniform1i(loc, v); }
static void GLI_GL_CALL fn_ps4_Uniform1f(GLint loc, GLfloat v) { glUniform1f(loc, v); }
static void GLI_GL_CALL fn_ps4_Uniform2f(GLint loc, GLfloat v0, GLfloat v1) { glUniform2f(loc, v0, v1); }
static void GLI_GL_CALL fn_ps4_Uniform4f(GLint loc, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) { glUniform4f(loc, v0, v1, v2, v3); }
static void GLI_GL_CALL fn_ps4_GenBuffers(GLsizei n, GLuint *buffers) { glGenBuffers(n, buffers); }
static void GLI_GL_CALL fn_ps4_DeleteBuffers(GLsizei n, const GLuint *buffers) { glDeleteBuffers(n, buffers); }
static void GLI_GL_CALL fn_ps4_BindBuffer(GLenum target, GLuint buffer) { glBindBuffer(target, buffer); }
static void GLI_GL_CALL fn_ps4_BufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage) { glBufferData(target, size, data, usage); }
static void GLI_GL_CALL fn_ps4_BufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) { glBufferSubData(target, offset, size, data); }
static void GLI_GL_CALL fn_ps4_VertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *ptr) { glVertexAttribPointer(index, size, type, norm, stride, ptr); }
static void GLI_GL_CALL fn_ps4_EnableVertexAttribArray(GLuint index) { glEnableVertexAttribArray(index); }
static void GLI_GL_CALL fn_ps4_DisableVertexAttribArray(GLuint index) { glDisableVertexAttribArray(index); }
static void GLI_GL_CALL fn_ps4_DrawArrays(GLenum mode, GLint first, GLsizei count) { glDrawArrays(mode, first, count); }
static void GLI_GL_CALL fn_ps4_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) { glDrawElements(mode, count, type, indices); }
static void GLI_GL_CALL fn_ps4_CullFace(GLenum mode) { glCullFace(mode); }
static void GLI_GL_CALL fn_ps4_Uniform4fv(GLint loc, GLsizei n, const GLfloat *v) { glUniform4fv(loc, n, v); }
static void GLI_GL_CALL fn_ps4_UniformMatrix4fv(GLint loc, GLsizei n, GLboolean transpose, const GLfloat *v) { glUniformMatrix4fv(loc, n, transpose, v); }
static void GLI_GL_CALL fn_ps4_PolygonOffset(GLfloat factor, GLfloat units) { glPolygonOffset(factor, units); }
static void GLI_GL_CALL fn_ps4_ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { glColorMask(r, g, b, a); }
static void GLI_GL_CALL fn_ps4_GenFramebuffers(GLsizei n, GLuint *ids) { glGenFramebuffers(n, ids); }
static void GLI_GL_CALL fn_ps4_DeleteFramebuffers(GLsizei n, const GLuint *ids) { glDeleteFramebuffers(n, ids); }
static void GLI_GL_CALL fn_ps4_BindFramebuffer(GLenum target, GLuint fb) { glBindFramebuffer(target, fb); }
static void GLI_GL_CALL fn_ps4_FramebufferTexture2D(GLenum target, GLenum att, GLenum textarget, GLuint tex, GLint level) { glFramebufferTexture2D(target, att, textarget, tex, level); }
static GLenum GLI_GL_CALL fn_ps4_CheckFramebufferStatus(GLenum target) { return glCheckFramebufferStatus(target); }
static void GLI_GL_CALL fn_ps4_GenerateMipmap(GLenum target) { glGenerateMipmap(target); }

static long fn_bLoadGLFunctions(void)
{
    /* Core OpenGL ES 2.0 entry points via lazy-PLT thunks (ZERO eager GLOB_DAT relocs) */
    GLI_g_stGL.p_fn_Viewport                = fn_ps4_Viewport;
    GLI_g_stGL.p_fn_Scissor                 = fn_ps4_Scissor;
    GLI_g_stGL.p_fn_Enable                  = fn_ps4_Enable;
    GLI_g_stGL.p_fn_Disable                 = fn_ps4_Disable;
    GLI_g_stGL.p_fn_ClearColor              = fn_ps4_ClearColor;
    GLI_g_stGL.p_fn_ClearDepth              = fn_vPS4ClearDepth;
    GLI_g_stGL.p_fn_Clear                   = fn_ps4_Clear;
    GLI_g_stGL.p_fn_Finish                  = fn_ps4_Finish;
    GLI_g_stGL.p_fn_DepthFunc               = fn_ps4_DepthFunc;
    GLI_g_stGL.p_fn_DepthMask               = fn_ps4_DepthMask;
    GLI_g_stGL.p_fn_BlendFunc               = fn_ps4_BlendFunc;
    GLI_g_stGL.p_fn_PixelStorei             = fn_ps4_PixelStorei;
    GLI_g_stGL.p_fn_GetIntegerv             = fn_ps4_GetIntegerv;
    GLI_g_stGL.p_fn_GetString               = fn_ps4_GetString;
    GLI_g_stGL.p_fn_GetError                = fn_ps4_GetError;
    GLI_g_stGL.p_fn_GenTextures             = fn_ps4_GenTextures;
    GLI_g_stGL.p_fn_DeleteTextures          = fn_ps4_DeleteTextures;
    GLI_g_stGL.p_fn_BindTexture             = fn_ps4_BindTexture;
    GLI_g_stGL.p_fn_TexImage2D              = fn_ps4_TexImage2D;
    GLI_g_stGL.p_fn_TexSubImage2D           = fn_ps4_TexSubImage2D;
    GLI_g_stGL.p_fn_TexParameteri           = fn_ps4_TexParameteri;
    GLI_g_stGL.p_fn_ActiveTexture           = fn_ps4_ActiveTexture;
    GLI_g_stGL.p_fn_CreateShader            = fn_ps4_CreateShader;
    GLI_g_stGL.p_fn_ShaderSource            = fn_ps4_ShaderSource;
    GLI_g_stGL.p_fn_CompileShader           = fn_ps4_CompileShader;
    GLI_g_stGL.p_fn_GetShaderiv             = fn_ps4_GetShaderiv;
    GLI_g_stGL.p_fn_GetShaderInfoLog        = fn_ps4_GetShaderInfoLog;
    GLI_g_stGL.p_fn_DeleteShader            = fn_ps4_DeleteShader;
    GLI_g_stGL.p_fn_CreateProgram           = fn_ps4_CreateProgram;
    GLI_g_stGL.p_fn_AttachShader            = fn_ps4_AttachShader;
    GLI_g_stGL.p_fn_BindAttribLocation      = fn_ps4_BindAttribLocation;
    GLI_g_stGL.p_fn_LinkProgram             = fn_ps4_LinkProgram;
    GLI_g_stGL.p_fn_GetProgramiv            = fn_ps4_GetProgramiv;
    GLI_g_stGL.p_fn_GetProgramInfoLog       = fn_ps4_GetProgramInfoLog;
    GLI_g_stGL.p_fn_DeleteProgram           = fn_ps4_DeleteProgram;
    GLI_g_stGL.p_fn_UseProgram              = fn_ps4_UseProgram;
    GLI_g_stGL.p_fn_GetUniformLocation      = fn_ps4_GetUniformLocation;
    GLI_g_stGL.p_fn_Uniform1i               = fn_ps4_Uniform1i;
    GLI_g_stGL.p_fn_Uniform1f               = fn_ps4_Uniform1f;
    GLI_g_stGL.p_fn_Uniform2f               = fn_ps4_Uniform2f;
    GLI_g_stGL.p_fn_Uniform4f               = fn_ps4_Uniform4f;
    GLI_g_stGL.p_fn_GenBuffers              = fn_ps4_GenBuffers;
    GLI_g_stGL.p_fn_DeleteBuffers           = fn_ps4_DeleteBuffers;
    GLI_g_stGL.p_fn_BindBuffer              = fn_ps4_BindBuffer;
    GLI_g_stGL.p_fn_BufferData              = fn_ps4_BufferData;
    GLI_g_stGL.p_fn_BufferSubData           = fn_ps4_BufferSubData;
    GLI_g_stGL.p_fn_VertexAttribPointer     = fn_ps4_VertexAttribPointer;
    GLI_g_stGL.p_fn_EnableVertexAttribArray = fn_ps4_EnableVertexAttribArray;
    GLI_g_stGL.p_fn_DisableVertexAttribArray = fn_ps4_DisableVertexAttribArray;
    GLI_g_stGL.p_fn_DrawArrays              = fn_ps4_DrawArrays;
    GLI_g_stGL.p_fn_DrawElements            = fn_ps4_DrawElements;
    GLI_g_stGL.p_fn_CullFace                = fn_ps4_CullFace;
    GLI_g_stGL.p_fn_TexBuffer               = fn_vPS4TexBufferStub;
    GLI_g_stGL.p_fn_Uniform4fv              = fn_ps4_Uniform4fv;
    GLI_g_stGL.p_fn_UniformMatrix4fv        = fn_ps4_UniformMatrix4fv;
    GLI_g_stGL.p_fn_PolygonOffset           = fn_ps4_PolygonOffset;
    GLI_g_stGL.p_fn_ColorMask               = fn_ps4_ColorMask;
    GLI_g_stGL.p_fn_DrawBuffer              = fn_vPS4DrawBuffer;
    GLI_g_stGL.p_fn_GenFramebuffers         = fn_ps4_GenFramebuffers;
    GLI_g_stGL.p_fn_DeleteFramebuffers      = fn_ps4_DeleteFramebuffers;
    GLI_g_stGL.p_fn_BindFramebuffer         = fn_ps4_BindFramebuffer;
    GLI_g_stGL.p_fn_FramebufferTexture2D    = fn_ps4_FramebufferTexture2D;
    GLI_g_stGL.p_fn_CheckFramebufferStatus  = fn_ps4_CheckFramebufferStatus;
    GLI_g_stGL.p_fn_GenerateMipmap          = fn_ps4_GenerateMipmap;

    /* OpenGL ES 3.0 entry points — resolved dynamically via eglGetProcAddress so 4.74
       GLES 2.0 Piglet modules never fail on missing PLT symbols. */
    *(void (**)(void))&GLI_g_stGL.p_fn_GenVertexArrays      = (void (*)(void))eglGetProcAddress("glGenVertexArrays");
    *(void (**)(void))&GLI_g_stGL.p_fn_DeleteVertexArrays   = (void (*)(void))eglGetProcAddress("glDeleteVertexArrays");
    *(void (**)(void))&GLI_g_stGL.p_fn_BindVertexArray      = (void (*)(void))eglGetProcAddress("glBindVertexArray");
    *(void (**)(void))&GLI_g_stGL.p_fn_VertexAttribIPointer = (void (*)(void))eglGetProcAddress("glVertexAttribIPointer");
    *(void (**)(void))&GLI_g_stGL.p_fn_BindBufferRange      = (void (*)(void))eglGetProcAddress("glBindBufferRange");
    *(void (**)(void))&GLI_g_stGL.p_fn_GetUniformBlockIndex = (void (*)(void))eglGetProcAddress("glGetUniformBlockIndex");
    *(void (**)(void))&GLI_g_stGL.p_fn_UniformBlockBinding  = (void (*)(void))eglGetProcAddress("glUniformBlockBinding");
    *(void (**)(void))&GLI_g_stGL.p_fn_ReadBuffer           = (void (*)(void))eglGetProcAddress("glReadBuffer");
    *(void (**)(void))&gs_p_fn_PS4DrawBuffers               = (void (*)(void))eglGetProcAddress("glDrawBuffers");

    if ( !GLI_g_stGL.p_fn_GenVertexArrays || !GLI_g_stGL.p_fn_DeleteVertexArrays
         || !GLI_g_stGL.p_fn_BindVertexArray || !GLI_g_stGL.p_fn_VertexAttribIPointer
         || !GLI_g_stGL.p_fn_BindBufferRange || !GLI_g_stGL.p_fn_GetUniformBlockIndex
         || !GLI_g_stGL.p_fn_UniformBlockBinding || !GLI_g_stGL.p_fn_ReadBuffer
         || !gs_p_fn_PS4DrawBuffers )
    {
        if ( !GLI_g_bPS4ES2Mode )
        {
            SDL_Log("PS4 Piglet: ES 3.0 entry points unavailable, using OpenGL ES 2.0 path");
        }
        GLI_g_bPS4ES2Mode = 1;
    }
    return 1;
}
#else
static const char gs_szGLSLVersion[] = "#version 330 core\n";

static void fn_vCloseHwRenderer(void);

/*
 ----------------------------------------------------------------------------------------
  Description : the GL functions of GLI_M_GLFUNCTIONS, from the current context
 ----------------------------------------------------------------------------------------
 */
static long fn_bLoadGLFunctions(void)
{
    long bOk = 1;

#define GLI_M_GLF(Ret, Name, Args)                                                          \
    *(SDL_FunctionPointer *)&GLI_g_stGL.p_fn_##Name = SDL_GL_GetProcAddress("gl" #Name);  \
    if ( GLI_g_stGL.p_fn_##Name == NULL ) { bOk = 0; }
    GLI_M_GLFUNCTIONS
#undef GLI_M_GLF

    return bOk;
}
#endif /* PS4 */
#if defined(PS4)
static void fn_vCloseHwRenderer(void);
#endif /* PS4 */

/* a shader of the sources in their order (NULL ends the list), after the version line */
static GLuint fn_uiCompileShader(GLenum eType, const char *szSource, ...)
{
    const char *a_szSource[8];
    GLsizei lNbSources = 0;
    GLuint uiShader;
    GLint iStatus = 0;
    char szLog[512];
    va_list stArgs;

    a_szSource[lNbSources++] = gs_szGLSLVersion;
    va_start(stArgs, szSource);
    for ( ; szSource != NULL && lNbSources < 8 ; szSource = va_arg(stArgs, const char *) )
    {
        a_szSource[lNbSources++] = szSource;
    }
    va_end(stArgs);
    uiShader = M_GL(CreateShader)(eType);
    M_GL(ShaderSource)(uiShader, lNbSources, a_szSource, NULL);
    M_GL(CompileShader)(uiShader);
    M_GL(GetShaderiv)(uiShader, GL_COMPILE_STATUS, &iStatus);
    if ( !iStatus )
    {
        M_GL(GetShaderInfoLog)(uiShader, sizeof(szLog), NULL, szLog);
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliGL3: shader: %s", szLog);
        M_GL(DeleteShader)(uiShader);
        return 0;
    }
    return uiShader;
}

/* a program of the two shaders (deleted here), its attributes at their index in
   a_szAttribute; the program's uniform locations; 0 when it does not link */
static long fn_bLinkProgram(GLI_tdstGLProgram *p_stProgram, GLuint uiVertex, GLuint uiFragment,
                            const char *const *a_szAttribute, long lNbAttributes)
{
    GLint iStatus = 0;
    char szLog[512];
    long lAttribute;

    memset(p_stProgram, 0, sizeof(*p_stProgram));
    if ( uiVertex == 0 || uiFragment == 0 )
    {
        if ( uiVertex != 0 ) M_GL(DeleteShader)(uiVertex);
        if ( uiFragment != 0 ) M_GL(DeleteShader)(uiFragment);
        SDL_SetError("OpenGL 3.3 shaders do not compile (log above)");
        return 0;
    }
    p_stProgram->uiProgram = M_GL(CreateProgram)();
    M_GL(AttachShader)(p_stProgram->uiProgram, uiVertex);
    M_GL(AttachShader)(p_stProgram->uiProgram, uiFragment);
    for ( lAttribute = 0 ; lAttribute < lNbAttributes ; lAttribute++ )
    {
        M_GL(BindAttribLocation)(p_stProgram->uiProgram, (GLuint)lAttribute, a_szAttribute[lAttribute]);
    }
    M_GL(LinkProgram)(p_stProgram->uiProgram);
    M_GL(DeleteShader)(uiVertex);
    M_GL(DeleteShader)(uiFragment);
    M_GL(GetProgramiv)(p_stProgram->uiProgram, GL_LINK_STATUS, &iStatus);
    if ( !iStatus )
    {
        M_GL(GetProgramInfoLog)(p_stProgram->uiProgram, sizeof(szLog), NULL, szLog);
        SDL_SetError("OpenGL 3.3 shader program does not link: %s", szLog);
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliGL3: %s", SDL_GetError());
        M_GL(DeleteProgram)(p_stProgram->uiProgram);
        p_stProgram->uiProgram = 0;
        return 0;
    }
    p_stProgram->iUScreenSize  = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_ScreenSize");
    p_stProgram->iUTexture     = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_Texture");
    p_stProgram->iUHasTexture  = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_HasTexture");
    p_stProgram->iUAlphaFormat = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_AlphaFormat");
    p_stProgram->iUColorOp     = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_ColorOp");
    p_stProgram->iUAlphaOp     = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_AlphaOp");
    p_stProgram->iUColorKey    = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_ColorKey");
    p_stProgram->iUAlphaTest   = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_AlphaTest");
    p_stProgram->iUAlphaRef    = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_AlphaRef");
    p_stProgram->iUFog         = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_Fog");
    p_stProgram->iUFogColor    = M_GL(GetUniformLocation)(p_stProgram->uiProgram, "u_FogColor");
    M_GL(UseProgram)(p_stProgram->uiProgram);
    M_GL(Uniform1i)(p_stProgram->iUTexture, 0);
    return 1;
}

/* the resident elements' program, vertex array and ring (ogl_hw.c); none when the program
   does not build or GL cannot hold the ring as a texture buffer: every element draw is then
   refused (the PC branch draws it) */
static void fn_vInitHwRenderer(void)
{
    static const char *const a_szAttribute[7] = { "a_Position", "a_Normal", "a_UV", "a_Tangent", "a_Point",
                                                  "a_EndPosition", "a_EndNormal" };
    GLint iMaxTexels = 0;
    GLuint uiBlock;
    long lProgram;

    gs_ulHwRingSize = C_ulHwRingSize;
#if !defined(PS4)
    M_GL(GetIntegerv)(GL_MAX_TEXTURE_BUFFER_SIZE, &iMaxTexels);
    if ( (GLsizeiptr)iMaxTexels < gs_ulHwRingSize / 4 )
    {
        SDL_Log("GliGL3: texture buffers of %d words, the elements need %ld: the PC branch draws them",
                iMaxTexels, (long)(gs_ulHwRingSize / 4));
        return;
    }
#else
    (void)iMaxTexels;
#endif /* !PS4 */
    if ( !fn_bLinkProgram(&gs_stHwProgram,
#if defined(PS4)
                          fn_uiCompileShader(GL_VERTEX_SHADER, "#define GLI_GL\n#define GLI_GLES3\n#define GLI_HW_SHADOW_MAP\n",
                                             gs_szHwLightShader, gs_szHwShadowShade, gs_szHwElementShader, NULL),
                          fn_uiCompileShader(GL_FRAGMENT_SHADER, "#define GLI_GL\n#define GLI_GLES3\n#define GLI_HW_CLIP\n#define GLI_HW_SHADOW_MAP\n",
                                             gs_szHwShadowShade, gs_szTLFragmentShader, NULL), a_szAttribute, 7) )
#else
                          fn_uiCompileShader(GL_VERTEX_SHADER, "#define GLI_GL\n#define GLI_HW_SHADOW_MAP\n",
                                             gs_szHwLightShader, gs_szHwShadowShade, gs_szHwElementShader, NULL),
                          fn_uiCompileShader(GL_FRAGMENT_SHADER, "#define GLI_GL\n#define GLI_HW_SHADOW_MAP\n",
                                             gs_szHwShadowShade, gs_szTLFragmentShader, NULL), a_szAttribute, 7) )
#endif /* PS4 */
    {
        SDL_Log("GliGL3: the elements' shaders do not build: the PC branch draws them");
        return;
    }
    if ( !fn_bLinkProgram(&gs_stHwPixelProgram,
#if defined(PS4)
                          fn_uiCompileShader(GL_VERTEX_SHADER, "#define GLI_GL\n#define GLI_GLES3\n#define GLI_HW_PIXEL\n#define GLI_HW_SHADOW_MAP\n",
                                             gs_szHwLightShader, gs_szHwShadowShade, gs_szHwElementShader, NULL),
                          fn_uiCompileShader(GL_FRAGMENT_SHADER, "#define GLI_GL\n#define GLI_GLES3\n#define GLI_HW_PIXEL\n#define GLI_HW_SHADOW_MAP\n#define GLI_HW_POINT_SHADOW\n",
                                             gs_szHwLightShader, gs_szHwShadowShade, gs_szHwFragmentShader, NULL),
                          a_szAttribute, 7) )
#else
                          fn_uiCompileShader(GL_VERTEX_SHADER, "#define GLI_GL\n#define GLI_HW_PIXEL\n#define GLI_HW_SHADOW_MAP\n",
                                             gs_szHwLightShader, gs_szHwShadowShade, gs_szHwElementShader, NULL),
                          fn_uiCompileShader(GL_FRAGMENT_SHADER, "#define GLI_GL\n#define GLI_HW_PIXEL\n#define GLI_HW_SHADOW_MAP\n#define GLI_HW_POINT_SHADOW\n",
                                             gs_szHwLightShader, gs_szHwShadowShade, gs_szHwFragmentShader, NULL),
                          a_szAttribute, 7) )
#endif /* PS4 */
    {
        SDL_Log("GliGL3: the per-pixel lighting shaders do not build: the elements are lit per point");
    }
    for ( lProgram = 0 ; lProgram < 2 ; lProgram++ )
    {
        GLuint uiProgram = lProgram == 0 ? gs_stHwProgram.uiProgram : gs_stHwPixelProgram.uiProgram;

        if ( uiProgram == 0 )
        {
            continue;
        }
        M_GL(UseProgram)(uiProgram);
        uiBlock = M_GL(GetUniformBlockIndex)(uiProgram, "GLI_tdstHwDrawData");
        M_GL(UniformBlockBinding)(uiProgram, uiBlock, 0);
#if !defined(PS4)
        M_GL(Uniform1i)(M_GL(GetUniformLocation)(uiProgram, "u_Points"), C_lHwPointsUnit);
#endif
        M_GL(Uniform1i)(M_GL(GetUniformLocation)(uiProgram, "u_Points4"), C_lHwPoints4Unit);
        M_GL(Uniform1i)(M_GL(GetUniformLocation)(uiProgram, "u_ShadowMap"), C_lShadowMapUnit);
        M_GL(Uniform1i)(M_GL(GetUniformLocation)(uiProgram, "u_Shadowed"), 0);
    }
    if ( gs_stHwPixelProgram.uiProgram != 0 )
    {
        M_GL(UseProgram)(gs_stHwPixelProgram.uiProgram);
        M_GL(Uniform1i)(M_GL(GetUniformLocation)(gs_stHwPixelProgram.uiProgram, "u_PointShadowMap0"), C_lPointShadowUnit);
        M_GL(Uniform1i)(M_GL(GetUniformLocation)(gs_stHwPixelProgram.uiProgram, "u_PointShadowMap1"), C_lPointShadowUnit + 1);
    }
    if ( fn_bLinkProgram(&gs_stHwShadowProgram,
#if defined(PS4)
                         fn_uiCompileShader(GL_VERTEX_SHADER, "#define GLI_GL\n#define GLI_GLES3\n", gs_szHwLightShader,
                                            gs_szHwShadowShader, NULL),
#else
                         fn_uiCompileShader(GL_VERTEX_SHADER, "#define GLI_GL\n", gs_szHwLightShader,
                                            gs_szHwShadowShader, NULL),
#endif /* PS4 */
                         fn_uiCompileShader(GL_FRAGMENT_SHADER, gs_szHwShadowFragmentShader, NULL), a_szAttribute, 7) )
    {
        uiBlock = M_GL(GetUniformBlockIndex)(gs_stHwShadowProgram.uiProgram, "GLI_tdstHwDrawData");
        M_GL(UniformBlockBinding)(gs_stHwShadowProgram.uiProgram, uiBlock, 0);
        gs_iUShadow = M_GL(GetUniformLocation)(gs_stHwShadowProgram.uiProgram, "u_Shadow");
        gs_iUShadowAlphaRef = M_GL(GetUniformLocation)(gs_stHwShadowProgram.uiProgram, "u_AlphaRef");
        gs_iUShadowCube = M_GL(GetUniformLocation)(gs_stHwShadowProgram.uiProgram, "u_Cube");
        gs_iUShadowPointLight = M_GL(GetUniformLocation)(gs_stHwShadowProgram.uiProgram, "u_PointLight");
        gs_iUShadowPointNear = M_GL(GetUniformLocation)(gs_stHwShadowProgram.uiProgram, "u_PointNear");
        M_GL(UseProgram)(gs_stHwShadowProgram.uiProgram);
        M_GL(Uniform1i)(M_GL(GetUniformLocation)(gs_stHwShadowProgram.uiProgram, "u_Texture"), 0);
    }
    else
    {
        SDL_Log("GliGL3: the shadow map's shaders do not build: no shadow map");
    }
    /* the Lighting page's shadows row: active with the program that draws the map */
    GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityShadows, gs_stHwShadowProgram.uiProgram != 0 ? 1 : 0);
    /* the Lighting page's per-pixel row: active with the program that lights per pixel */
    GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityPixelLighting, gs_stHwPixelProgram.uiProgram != 0 ? 1 : 0);
    M_GL(GetIntegerv)(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &gs_iHwRingAlign);
    if ( gs_iHwRingAlign < 16 )
    {
        gs_iHwRingAlign = 16;
    }

    M_GL(GenBuffers)(1, &gs_uiHwRing);
    M_GL(BindBuffer)(GL_UNIFORM_BUFFER, gs_uiHwRing);
    M_GL(BufferData)(GL_UNIFORM_BUFFER, gs_ulHwRingSize, NULL, GL_STREAM_DRAW);
    gs_ulHwRingUsed = 0;
#if defined(PS4)
    /* GLES 3.0 has no GL_TEXTURE_BUFFER: store the 4 MB ring in a 1024 x 256 GL_RGBA32UI 2D texture */
    gs_uiHwPoints = 0;
    M_GL(GenTextures)(1, &gs_uiHwPoints4);
    M_GL(ActiveTexture)(GL_TEXTURE0 + C_lHwPoints4Unit);
    M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiHwPoints4);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    M_GL(TexImage2D)(GL_TEXTURE_2D, 0, GL_RGBA32UI, 1024, (GLsizei)(gs_ulHwRingSize / (1024 * 16)),
                     0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, NULL);
    M_GL(ActiveTexture)(GL_TEXTURE0);
#else
    M_GL(GenTextures)(1, &gs_uiHwPoints);
    M_GL(ActiveTexture)(GL_TEXTURE0 + C_lHwPointsUnit);
    M_GL(BindTexture)(GL_TEXTURE_BUFFER, gs_uiHwPoints);
    M_GL(TexBuffer)(GL_TEXTURE_BUFFER, GL_R32UI, gs_uiHwRing);
    M_GL(GenTextures)(1, &gs_uiHwPoints4);
    M_GL(ActiveTexture)(GL_TEXTURE0 + C_lHwPoints4Unit);
    M_GL(BindTexture)(GL_TEXTURE_BUFFER, gs_uiHwPoints4);
    M_GL(TexBuffer)(GL_TEXTURE_BUFFER, GL_RGBA32UI, gs_uiHwRing);
    M_GL(ActiveTexture)(GL_TEXTURE0);
#endif /* PS4 */

    M_GL(GenVertexArrays)(1, &gs_uiHwVertexArray);
    M_GL(BindVertexArray)(gs_uiHwVertexArray);
    M_GL(EnableVertexAttribArray)(C_lAttribHwPosition);
    M_GL(EnableVertexAttribArray)(C_lAttribHwNormal);
    M_GL(EnableVertexAttribArray)(C_lAttribHwUV);
    M_GL(EnableVertexAttribArray)(C_lAttribHwTangent);
    M_GL(EnableVertexAttribArray)(C_lAttribHwPoint);
    M_GL(BindVertexArray)(gs_uiVertexArray);
    if ( M_GL(GetError)() != GL_NO_ERROR )
    {
        SDL_Log("GliGL3: the elements' buffers fail: the PC branch draws them");
        fn_vCloseHwRenderer();
    }
}

/* the tone map's picture and depth gone; the window is the target */
static void fn_vDestroyBloom(void)
{
    if ( gs_uiBloomFramebuffer != 0 )
    {
        M_GL(DeleteFramebuffers)(1, &gs_uiBloomFramebuffer);
    }
    if ( gs_uiBloomImage != 0 )
    {
        M_GL(DeleteTextures)(1, &gs_uiBloomImage);
    }
    gs_uiBloomFramebuffer = gs_uiBloomImage = 0;
}

static void fn_vDestroyFrameTarget(void)
{
    fn_vDestroyBloom();
    if ( gs_uiTargetFramebuffer != 0 )
    {
        M_GL(BindFramebuffer)(GL_FRAMEBUFFER, 0);
        M_GL(DeleteFramebuffers)(1, &gs_uiTargetFramebuffer);
    }
    if ( gs_uiTargetColor != 0 )
    {
        M_GL(DeleteTextures)(1, &gs_uiTargetColor);
    }
    if ( gs_uiTargetDepth != 0 )
    {
        M_GL(DeleteTextures)(1, &gs_uiTargetDepth);
    }
    gs_uiTargetFramebuffer = gs_uiTargetColor = gs_uiTargetDepth = 0;
    gs_lTargetWidth = gs_lTargetHeight = 0;
}

/* a texture of the target (on the pass's unit: unit 0's binding is the draws'), one level */
static GLuint fn_uiMakeTargetTexture(GLint iFormat, GLenum eFormat, GLenum eType)
{
    GLuint uiTexture = 0;

    M_GL(GenTextures)(1, &uiTexture);
    M_GL(ActiveTexture)(GL_TEXTURE0 + C_lToneMapUnit);
    M_GL(BindTexture)(GL_TEXTURE_2D, uiTexture);
    M_GL(TexImage2D)(GL_TEXTURE_2D, 0, iFormat, gs_lDrawableWidth, gs_lDrawableHeight, 0, eFormat, eType, NULL);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    M_GL(ActiveTexture)(GL_TEXTURE0);
    return uiTexture;
}

/* the tone map's picture (16-bit floats) and depth at the drawable's size; 0 when GL cannot */
static long fn_bMakeFrameTarget(void)
{
    gs_uiTargetColor = fn_uiMakeTargetTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT);
    gs_uiTargetDepth = fn_uiMakeTargetTexture(GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT);
    M_GL(GenFramebuffers)(1, &gs_uiTargetFramebuffer);
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
    M_GL(FramebufferTexture2D)(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gs_uiTargetColor, 0);
    M_GL(FramebufferTexture2D)(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, gs_uiTargetDepth, 0);
    M_GL(DrawBuffer)(GL_COLOR_ATTACHMENT0);
    M_GL(ReadBuffer)(GL_COLOR_ATTACHMENT0);
    if ( M_GL(CheckFramebufferStatus)(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE || M_GL(GetError)() != GL_NO_ERROR )
    {
        SDL_Log("GliGL3: the tone map's picture is not complete: no tone map");
        fn_vDestroyFrameTarget();
        return 0;
    }
    gs_lTargetWidth = gs_lDrawableWidth;
    gs_lTargetHeight = gs_lDrawableHeight;
    return 1;
}

/* the bloom's image of half the picture's size with its mips and its target; 0 when GL cannot
   (the frame's target is bound again) */
static long fn_bMakeBloom(void)
{
    long lLevel, lW, lH;

    gs_lBloomWidth = (gs_lTargetWidth + 1) / 2;
    gs_lBloomHeight = (gs_lTargetHeight + 1) / 2;
    M_GL(GenTextures)(1, &gs_uiBloomImage);
    M_GL(ActiveTexture)(GL_TEXTURE0 + C_lBloomUnit);
    M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiBloomImage);
    for ( lLevel = 0, lW = gs_lBloomWidth, lH = gs_lBloomHeight ; lLevel < C_lNbBloomLevels ; lLevel++ )
    {
        M_GL(TexImage2D)(GL_TEXTURE_2D, (GLint)lLevel, GL_RGBA16F, lW, lH, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
        lW = lW > 1 ? lW / 2 : 1;
        lH = lH > 1 ? lH / 2 : 1;
    }
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, C_lNbBloomLevels - 1);
    M_GL(ActiveTexture)(GL_TEXTURE0);
    M_GL(GenFramebuffers)(1, &gs_uiBloomFramebuffer);
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiBloomFramebuffer);
    M_GL(FramebufferTexture2D)(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gs_uiBloomImage, 0);
    M_GL(DrawBuffer)(GL_COLOR_ATTACHMENT0);
    M_GL(ReadBuffer)(GL_COLOR_ATTACHMENT0);
    if ( M_GL(CheckFramebufferStatus)(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE || M_GL(GetError)() != GL_NO_ERROR )
    {
        SDL_Log("GliGL3: the bloom's image is not complete: no bloom");
        fn_vDestroyBloom();
        M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
        return 0;
    }
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
    return 1;
}

/*
 ----------------------------------------------------------------------------------------
  Description : the frame's target bound: with the tone map asked (and its pass built), the
                floating-point picture, made again when the drawable's size changed;
                otherwise the window
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_fn_vBindFrameTarget(void)
{
    long bToneMap = gs_stToneMapProgram.uiProgram != 0 && !gs_bTargetFailed
                    && GLD_PC_lGetQuality(GLD_PC_C_lQualityToneMap) == 1;
    long bBloom;

    if ( gs_uiProgram == 0 )
    {
        return;
    }
    if ( gs_uiTargetFramebuffer != 0
         && (!bToneMap || gs_lTargetWidth != gs_lDrawableWidth || gs_lTargetHeight != gs_lDrawableHeight) )
    {
        fn_vDestroyFrameTarget();
    }
    if ( bToneMap && gs_uiTargetFramebuffer == 0 && !fn_bMakeFrameTarget() )
    {
        gs_bTargetFailed = 1;
        GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityToneMap, 0);
    }
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
    /* the bloom: with the picture, made or dropped as asked */
    bBloom = gs_uiTargetFramebuffer != 0 && gs_stToneMapBloomProgram.uiProgram != 0 && !gs_bBloomFailed
             && GLD_PC_lGetQuality(GLD_PC_C_lQualityBloom) == 1;
    if ( !bBloom && gs_uiBloomImage != 0 )
    {
        fn_vDestroyBloom();
    }
    if ( bBloom && gs_uiBloomImage == 0 && !fn_bMakeBloom() )
    {
        gs_bBloomFailed = 1;
        GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityBloom, 0);
    }
}

/*
 ----------------------------------------------------------------------------------------
  Description : with the tone map, the frame's picture brought into the window by one
                triangle over it (no depth, no blending); the window stays bound until the
                next GLI_fn_vBindFrameTarget, and every state the draws set is set again
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_fn_vToneMap(void)
{
    if ( gs_uiTargetFramebuffer == 0 )
    {
        return;
    }
    M_GL(BindVertexArray)(gs_uiToneMapVertexArray);
    M_GL(Disable)(GL_DEPTH_TEST);
    M_GL(Disable)(GL_BLEND);
    M_GL(Disable)(GL_SCISSOR_TEST);
    M_GL(Disable)(GL_CULL_FACE);
#if !defined(PS4)
    M_GL(Disable)(GL_CLIP_DISTANCE0);
#endif
    M_GL(ColorMask)(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    M_GL(ActiveTexture)(GL_TEXTURE0 + C_lToneMapUnit);
    M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiTargetColor);
    if ( gs_uiBloomImage != 0 )
    {
        /* what the picture drew above white into the bloom's first mip, the others made from it */
        M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiBloomFramebuffer);
        M_GL(Viewport)(0, 0, gs_lBloomWidth, gs_lBloomHeight);
        M_GL(UseProgram)(gs_stBloomProgram.uiProgram);
        M_GL(DrawArrays)(GL_TRIANGLES, 0, 3);
        M_GL(ActiveTexture)(GL_TEXTURE0 + C_lBloomUnit);
        M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiBloomImage);
        M_GL(GenerateMipmap)(GL_TEXTURE_2D);
    }
    M_GL(ActiveTexture)(GL_TEXTURE0);
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, 0);
    M_GL(Viewport)(0, 0, gs_lTargetWidth, gs_lTargetHeight);
    M_GL(UseProgram)(gs_uiBloomImage != 0 ? gs_stToneMapBloomProgram.uiProgram : gs_stToneMapProgram.uiProgram);
    M_GL(DrawArrays)(GL_TRIANGLES, 0, 3);
    gs_p_stProgram = &gs_stToneMapProgram;  /* the next draw's program is selected anew */
    M_GL(Viewport)(0, 0, gs_lDrawableWidth, gs_lDrawableHeight);
    gs_stCache.bValid = 0;
    gs_bStatesChanged = 1;
}

/*
 ----------------------------------------------------------------------------------------
  Description : GL functions, shader program, vertex buffer; with the context current
 ----------------------------------------------------------------------------------------
 */
long __cdecl GLI_GL3_fn_bInitRenderer(void)
{
    /* at their index: C_lAttribPosition .. C_lAttribUV */
    static const char *const a_szAttribute[4] = { "a_Position", "a_Color", "a_Specular", "a_UV" };

    if ( !fn_bLoadGLFunctions() )
    {
        SDL_SetError("OpenGL 3.3 functions missing");
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliGL3: %s", SDL_GetError());
        return 0;
    }

#if defined(PS4)
    if ( !GLI_g_bPS4ES2Mode )
    {
        if ( !fn_bLinkProgram(&gs_stTLProgram, fn_uiCompileShader(GL_VERTEX_SHADER, gs_szTLVertexShader, NULL),
                              fn_uiCompileShader(GL_FRAGMENT_SHADER, gs_szTLFragmentShader, NULL), a_szAttribute, 4) )
        {
            SDL_Log("PS4 Piglet: GLSL ES 3.00 shaders rejected, falling back to OpenGL ES 2.0 (#version 100)");
            GLI_g_bPS4ES2Mode = 1;
        }
    }
    if ( GLI_g_bPS4ES2Mode )
    {
        if ( !fn_bLinkProgram(&gs_stTLProgram,
                              fn_uiCompileRawShader(GL_VERTEX_SHADER, gs_szPS4ES2TLVertexShader),
                              fn_uiCompileRawShader(GL_FRAGMENT_SHADER, gs_szPS4ES2TLFragmentShader),
                              a_szAttribute, 4) )
        {
            return 0;
        }
    }
#else
    if ( !fn_bLinkProgram(&gs_stTLProgram, fn_uiCompileShader(GL_VERTEX_SHADER, gs_szTLVertexShader, NULL),
                          fn_uiCompileShader(GL_FRAGMENT_SHADER, gs_szTLFragmentShader, NULL), a_szAttribute, 4) )
    {
        return 0;
    }
#endif /* PS4 */
    gs_uiProgram = gs_stTLProgram.uiProgram;
    gs_p_stProgram = &gs_stTLProgram;
#if defined(PS4)
    /* Query actual post-link attribute locations (Piglet/Shacc may assign locations differently from BindAttribLocation) */
    gs_iPS4AttribPosition = glGetAttribLocation(gs_uiProgram, "a_Position");
    gs_iPS4AttribColor    = glGetAttribLocation(gs_uiProgram, "a_Color");
    gs_iPS4AttribSpecular = glGetAttribLocation(gs_uiProgram, "a_Specular");
    gs_iPS4AttribUV       = glGetAttribLocation(gs_uiProgram, "a_UV");
    PS4_fn_vLog("PS4 GL: TL attribs pos=%d col=%d spec=%d uv=%d | uniforms scr=%d tex=%d hasTex=%d colOp=%d alpOp=%d",
                (int)gs_iPS4AttribPosition, (int)gs_iPS4AttribColor,
                (int)gs_iPS4AttribSpecular, (int)gs_iPS4AttribUV,
                (int)gs_stTLProgram.iUScreenSize, (int)gs_stTLProgram.iUTexture,
                (int)gs_stTLProgram.iUHasTexture, (int)gs_stTLProgram.iUColorOp,
                (int)gs_stTLProgram.iUAlphaOp);
#endif

#if defined(PS4)
    if ( !GLI_g_bPS4ES2Mode )
    {
        M_GL(GenVertexArrays)(1, &gs_uiVertexArray);
        M_GL(BindVertexArray)(gs_uiVertexArray);
    }
    else
    {
        gs_uiVertexArray = 0;
    }
#else
    M_GL(GenVertexArrays)(1, &gs_uiVertexArray);
    M_GL(BindVertexArray)(gs_uiVertexArray);
#endif
    M_GL(GenBuffers)(1, &gs_uiVertexBuffer);
    M_GL(BindBuffer)(GL_ARRAY_BUFFER, gs_uiVertexBuffer);
    gs_lNbFrameVertices = 0;
    gs_lNbFrameDraws = 0;
    gs_bStatesChanged = 1;
    gs_stCache.bValid = 0;
#if defined(PS4)
    if ( GLI_g_bPS4ES2Mode )
    {
        fn_vBindTLVertexAttribs();
    }
    else
#endif
    {
        M_GL(VertexAttribPointer)(C_lAttribPosition, 4, GL_FLOAT, GL_FALSE, sizeof(GLI_tdstTLVertex),
                                  (const void *)offsetof(GLI_tdstTLVertex, sx));
        M_GL(VertexAttribPointer)(C_lAttribColor, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GLI_tdstTLVertex),
                                  (const void *)offsetof(GLI_tdstTLVertex, color));
        M_GL(VertexAttribPointer)(C_lAttribSpecular, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GLI_tdstTLVertex),
                                  (const void *)offsetof(GLI_tdstTLVertex, specular));
        M_GL(VertexAttribPointer)(C_lAttribUV, 2, GL_FLOAT, GL_FALSE, sizeof(GLI_tdstTLVertex),
                                  (const void *)offsetof(GLI_tdstTLVertex, tu));
        M_GL(EnableVertexAttribArray)(C_lAttribPosition);
        M_GL(EnableVertexAttribArray)(C_lAttribColor);
        M_GL(EnableVertexAttribArray)(C_lAttribSpecular);
        M_GL(EnableVertexAttribArray)(C_lAttribUV);
    }

    M_GL(GenTextures)(1, &gs_uiBitmapTexture);
    gs_lBitmapWidth = 0;
    gs_lBitmapHeight = 0;
    M_GL(PixelStorei)(GL_UNPACK_ALIGNMENT, 1);
    M_GL(Disable)(GL_CULL_FACE);
    M_GL(Disable)(GL_DITHER);

#if defined(PS4)
    if ( GLI_g_bPS4ES2Mode )
    {
        /* OpenGL ES 2.0 path: PC TLVertex renderer (100% compatible with 4.74 Piglet/Shacc) */
        GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityShadows, 0);
        GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityPixelLighting, 0);
        GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityToneMap, 0);
        GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityBloom, 0);
        gs_bTargetFailed = 1;
        gs_bBloomFailed = 1;
        M_GL(UseProgram)(gs_uiProgram);
        GLI_GL3_fn_vResetRenderStates();
        return 1;
    }
#endif /* PS4 */

    fn_vInitHwRenderer();
    /* the tone map's pass; none: the window stays the target */
    if ( fn_bLinkProgram(&gs_stToneMapProgram, fn_uiCompileShader(GL_VERTEX_SHADER, gs_szToneMapVertexShader, NULL),
                         fn_uiCompileShader(GL_FRAGMENT_SHADER, gs_szToneMapCurve, gs_szToneMapFragmentShader, NULL),
                         NULL, 0) )
    {
        M_GL(Uniform1i)(gs_stToneMapProgram.iUTexture, C_lToneMapUnit);
        M_GL(GenVertexArrays)(1, &gs_uiToneMapVertexArray);
    }
    else
    {
        SDL_Log("GliGL3: the tone map's shaders do not build: no tone map");
    }
    /* the bloom's passes, with the tone map's */
    if ( gs_stToneMapProgram.uiProgram != 0
         && fn_bLinkProgram(&gs_stBloomProgram, fn_uiCompileShader(GL_VERTEX_SHADER, gs_szToneMapVertexShader, NULL),
                            fn_uiCompileShader(GL_FRAGMENT_SHADER, gs_szToneMapCurve, gs_szBloomFragmentShader, NULL),
                            NULL, 0) )
    {
        M_GL(Uniform1i)(gs_stBloomProgram.iUTexture, C_lToneMapUnit);
        if ( fn_bLinkProgram(&gs_stToneMapBloomProgram, fn_uiCompileShader(GL_VERTEX_SHADER, gs_szToneMapVertexShader, NULL),
                             fn_uiCompileShader(GL_FRAGMENT_SHADER, "#define GLI_BLOOM\n", gs_szToneMapCurve,
                                                gs_szToneMapFragmentShader, NULL), NULL, 0) )
        {
            M_GL(Uniform1i)(gs_stToneMapBloomProgram.iUTexture, C_lToneMapUnit);
            M_GL(Uniform1i)(M_GL(GetUniformLocation)(gs_stToneMapBloomProgram.uiProgram, "u_Bloom"), C_lBloomUnit);
        }
    }
    if ( gs_stToneMapProgram.uiProgram != 0 && gs_stToneMapBloomProgram.uiProgram == 0 )
    {
        SDL_Log("GliGL3: the bloom's shaders do not build: no bloom");
    }
    GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityToneMap, gs_stToneMapProgram.uiProgram != 0 ? 1 : 0);
    GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityBloom, gs_stToneMapBloomProgram.uiProgram != 0 ? 1 : 0);
    gs_bTargetFailed = 0;
    gs_bBloomFailed = 0;
    M_GL(UseProgram)(gs_uiProgram);
    GLI_GL3_fn_vResetRenderStates();
    return 1;
}

void __cdecl GLI_GL3_fn_vCloseRenderer(void)
{
    gs_lNbFrameVertices = 0;
    gs_lNbFrameDraws = 0;
    if ( gs_uiProgram != 0 )
    {
        fn_vCloseHwRenderer();
        fn_vDestroyFrameTarget();
        if ( gs_stToneMapProgram.uiProgram != 0 )
        {
            M_GL(DeleteProgram)(gs_stToneMapProgram.uiProgram);
            M_GL(DeleteVertexArrays)(1, &gs_uiToneMapVertexArray);
        }
        if ( gs_stBloomProgram.uiProgram != 0 )
        {
            M_GL(DeleteProgram)(gs_stBloomProgram.uiProgram);
        }
        if ( gs_stToneMapBloomProgram.uiProgram != 0 )
        {
            M_GL(DeleteProgram)(gs_stToneMapBloomProgram.uiProgram);
        }
        memset(&gs_stToneMapProgram, 0, sizeof(gs_stToneMapProgram));
        memset(&gs_stBloomProgram, 0, sizeof(gs_stBloomProgram));
        memset(&gs_stToneMapBloomProgram, 0, sizeof(gs_stToneMapBloomProgram));
        gs_uiToneMapVertexArray = 0;
        M_GL(DeleteProgram)(gs_uiProgram);
        M_GL(DeleteBuffers)(1, &gs_uiVertexBuffer);
        if ( gs_uiVertexArray != 0 && M_GL(DeleteVertexArrays) != NULL )
        {
            M_GL(DeleteVertexArrays)(1, &gs_uiVertexArray);
        }
        M_GL(DeleteTextures)(1, &gs_uiBitmapTexture);
    }
    gs_uiProgram = 0;
    gs_stTLProgram.uiProgram = 0;
    gs_p_stProgram = &gs_stTLProgram;
    gs_uiVertexBuffer = 0;
    gs_uiVertexArray = 0;
    gs_uiBitmapTexture = 0;
#if defined(PS4)
    gs_lPS4BitmapPotW = 0;
    gs_lPS4BitmapPotH = 0;
    gs_lPS4BitmapSrcW = 0;
    gs_lPS4BitmapSrcH = 0;
#endif /* PS4 */
    gs_lBitmapWidth = 0;
    gs_lBitmapHeight = 0;
    gs_p_stTexture = NULL;
}

/*
 ----------------------------------------------------------------------------------------
  Description : the states a new Direct3D 6 device starts with, then the ones the driver
                sets on it after creating it (GLI_GL3_CreateOrResetDevice of that driver)
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_GL3_fn_vResetRenderStates(void)
{
    GLI_fn_vFlushDraws(1);
    memset(gs_a_ulRenderState, 0, sizeof(gs_a_ulRenderState));
    memset(gs_a_ulStageState, 0, sizeof(gs_a_ulStageState));
    gs_a_ulRenderState[GLI_D3DRS_ZWRITEENABLE] = 1;
    gs_a_ulRenderState[GLI_D3DRS_SRCBLEND] = GLI_D3DBLEND_ONE;
    gs_a_ulRenderState[GLI_D3DRS_DESTBLEND] = 1;            /* D3DBLEND_ZERO */
    gs_a_ulRenderState[GLI_D3DRS_ALPHAFUNC] = GLI_D3DCMP_ALWAYS;

    gs_a_ulRenderState[GLI_D3DRS_ZENABLE] = 1;
    gs_a_ulRenderState[GLI_D3DRS_ZFUNC] = GLI_D3DCMP_GREATEREQUAL;
    gs_a_ulRenderState[GLI_D3DRS_DITHERENABLE] = 1;
    gs_a_ulRenderState[GLI_D3DRS_SPECULARENABLE] = 0;
    gs_a_ulRenderState[GLI_D3DRS_TEXTUREPERSPECTIVE] = 1;
    gs_a_ulRenderState[GLI_D3DRS_CULLMODE] = GLI_D3DCULL_NONE;
    gs_a_ulStageState[GLI_D3DTSS_COLORARG1] = GLI_D3DTA_TEXTURE;
    gs_a_ulStageState[GLI_D3DTSS_COLORARG2] = GLI_D3DTA_DIFFUSE;
    gs_a_ulStageState[GLI_D3DTSS_COLOROP] = GLI_D3DTOP_MODULATE;
    gs_a_ulStageState[GLI_D3DTSS_ALPHAARG1] = GLI_D3DTA_TEXTURE;
    gs_a_ulStageState[GLI_D3DTSS_ALPHAARG2] = GLI_D3DTA_DIFFUSE;
    gs_a_ulStageState[GLI_D3DTSS_ALPHAOP] = 2;              /* D3DTOP_SELECTARG1 */
    gs_a_ulStageState[GLI_D3DTSS_ADDRESSU] = GLI_D3DTADDRESS_WRAP;
    gs_a_ulStageState[GLI_D3DTSS_ADDRESSV] = GLI_D3DTADDRESS_WRAP;
    gs_a_ulRenderState[GLI_D3DRS_ALPHATESTENABLE] = 0;
    gs_a_ulRenderState[GLI_D3DRS_ALPHAFUNC] = GLI_D3DCMP_GREATEREQUAL;
    gs_a_ulRenderState[GLI_D3DRS_ALPHAREF] = 0xc0;
    gs_p_stTexture = NULL;
}

void __cdecl GLI_GL3_fn_vSetViewport(long lScreenWidth, long lScreenHeight, long lDrawableWidth, long lDrawableHeight)
{
    GLI_fn_vFlushDraws(0);
    fn_vSelectProgram(&gs_stTLProgram);
    gs_xScreenWidth = (float)(lScreenWidth > 0 ? lScreenWidth : 1);
    gs_xScreenHeight = (float)(lScreenHeight > 0 ? lScreenHeight : 1);
    gs_lDrawableWidth = lDrawableWidth;
    gs_lDrawableHeight = lDrawableHeight;
    GLI_fn_vBindFrameTarget();
    M_GL(Viewport)(0, 0, lDrawableWidth, lDrawableHeight);
    M_GL(Uniform2f)(gs_p_stProgram->iUScreenSize, gs_xScreenWidth, gs_xScreenHeight);
}

/*
 ----------------------------------------------------------------------------------------
  Description : the four device calls of the shared files (GLI_DRV_M_*)
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_GL3_fn_vSetRenderState(DWORD ulState, DWORD ulValue)
{
    if ( ulState < C_lNbRenderStates )
    {
        if ( gs_a_ulRenderState[ulState] != ulValue )
            gs_bStatesChanged = 1;
        gs_a_ulRenderState[ulState] = ulValue;
    }
}

void __cdecl GLI_GL3_fn_vSetTextureStageState(DWORD ulStage, DWORD ulType, DWORD ulValue)
{
    if ( ulStage == 0 && ulType < C_lNbStageStates )
    {
        if ( gs_a_ulStageState[ulType] != ulValue )
            gs_bStatesChanged = 1;
        gs_a_ulStageState[ulType] = ulValue;
    }
}

void __cdecl GLI_GL3_fn_vSetTexture(DWORD ulStage, void *p_vTexture)
{
    if ( ulStage == 0 )
    {
        if ( gs_p_stTexture != (GLI_tdstGLTexture *)p_vTexture )
            gs_bStatesChanged = 1;
        gs_p_stTexture = (GLI_tdstGLTexture *)p_vTexture;
    }
}

static GLenum fn_eCompareFunc(DWORD ulD3DCmp)
{
    /* D3DCMP_NEVER (1) .. D3DCMP_ALWAYS (8) are GL_NEVER .. GL_ALWAYS in the same order */
    if ( ulD3DCmp < 1 || ulD3DCmp > 8 )
    {
        return GL_ALWAYS;
    }
    return (GLenum)(GL_NEVER + ulD3DCmp - 1);
}

static GLenum fn_eBlendFactor(DWORD ulD3DBlend)
{
    switch ( ulD3DBlend )
    {
    case 1:  return GL_ZERO;
    case 2:  return GL_ONE;
    case 3:  return GL_SRC_COLOR;
    case 4:  return GL_ONE_MINUS_SRC_COLOR;
    case 5:  return GL_SRC_ALPHA;
    case 6:  return GL_ONE_MINUS_SRC_ALPHA;
    case 7:  return GL_DST_ALPHA;
    case 8:  return GL_ONE_MINUS_DST_ALPHA;
    case 9:  return GL_DST_COLOR;
    case 10: return GL_ONE_MINUS_DST_COLOR;
    default: return GL_ONE;
    }
}

static GLint fn_iWrapMode(DWORD ulD3DAddress)
{
    if ( ulD3DAddress == GLI_D3DTADDRESS_CLAMP )
        return GL_CLAMP_TO_EDGE;
    if ( ulD3DAddress == 2 ) /* D3DTADDRESS_MIRROR */
        return GL_MIRRORED_REPEAT;
    return GL_REPEAT;
}

/* a GL state or uniform set only when its value differs from the one applied last */
#define M_CacheSet(Field, Value, Call)                                  \
    if ( !gs_stCache.bValid || gs_stCache.Field != (Value) )            \
    {                                                                   \
        gs_stCache.Field = (Value);                                     \
        Call;                                                           \
    }

/* the device states a draw is made under */
static void fn_vCaptureStates(GLI_tdstGLDraw *p_stDraw)
{
    p_stDraw->ulZEnable          = gs_a_ulRenderState[GLI_D3DRS_ZENABLE];
    p_stDraw->ulZFunc            = gs_a_ulRenderState[GLI_D3DRS_ZFUNC];
    p_stDraw->ulZWriteEnable     = gs_a_ulRenderState[GLI_D3DRS_ZWRITEENABLE];
    p_stDraw->ulAlphaBlendEnable = gs_a_ulRenderState[GLI_D3DRS_ALPHABLENDENABLE];
    p_stDraw->ulSrcBlend         = gs_a_ulRenderState[GLI_D3DRS_SRCBLEND];
    p_stDraw->ulDestBlend        = gs_a_ulRenderState[GLI_D3DRS_DESTBLEND];
    p_stDraw->ulAlphaTestEnable  = gs_a_ulRenderState[GLI_D3DRS_ALPHATESTENABLE];
    p_stDraw->ulAlphaFunc        = gs_a_ulRenderState[GLI_D3DRS_ALPHAFUNC];
    p_stDraw->ulAlphaRef         = gs_a_ulRenderState[GLI_D3DRS_ALPHAREF];
    p_stDraw->ulFogEnable        = gs_a_ulRenderState[GLI_D3DRS_FOGENABLE];
    p_stDraw->ulFogColor         = gs_a_ulRenderState[GLI_D3DRS_FOGCOLOR];
    p_stDraw->ulColorKeyEnable   = gs_a_ulRenderState[GLI_D3DRS_COLORKEYENABLE];
    p_stDraw->ulColorOp          = gs_a_ulStageState[GLI_D3DTSS_COLOROP];
    p_stDraw->ulAlphaOp          = gs_a_ulStageState[GLI_D3DTSS_ALPHAOP];
    p_stDraw->ulAddressU         = gs_a_ulStageState[GLI_D3DTSS_ADDRESSU];
    p_stDraw->ulAddressV         = gs_a_ulStageState[GLI_D3DTSS_ADDRESSV];
    p_stDraw->p_stTexture        = gs_p_stTexture;
}

/* GL state and uniforms from a draw's device states: the ones that differ from GL's */
static void fn_vApplyStates(const GLI_tdstGLDraw *p_stDraw)
{
    GLboolean bDepthTest = p_stDraw->ulZEnable ? GL_TRUE : GL_FALSE;
    GLboolean bBlend = p_stDraw->ulAlphaBlendEnable ? GL_TRUE : GL_FALSE;
    GLint iHasTexture = p_stDraw->p_stTexture != NULL;
    DWORD ulFog = p_stDraw->ulFogColor;

    M_CacheSet(bDepthTest, bDepthTest,
               if ( bDepthTest ) M_GL(Enable)(GL_DEPTH_TEST); else M_GL(Disable)(GL_DEPTH_TEST))
    if ( bDepthTest || !gs_stCache.bValid )
    {
        M_CacheSet(eDepthFunc, fn_eCompareFunc(p_stDraw->ulZFunc),
                   M_GL(DepthFunc)(gs_stCache.eDepthFunc))
    }
    M_CacheSet(bDepthMask, p_stDraw->ulZWriteEnable ? GL_TRUE : GL_FALSE,
               M_GL(DepthMask)(gs_stCache.bDepthMask))

    M_CacheSet(bBlend, bBlend, if ( bBlend ) M_GL(Enable)(GL_BLEND); else M_GL(Disable)(GL_BLEND))
    if ( bBlend || !gs_stCache.bValid )
    {
        GLenum eSrc = fn_eBlendFactor(p_stDraw->ulSrcBlend);
        GLenum eDst = fn_eBlendFactor(p_stDraw->ulDestBlend);

        if ( !gs_stCache.bValid || gs_stCache.eBlendSrc != eSrc || gs_stCache.eBlendDst != eDst )
        {
            gs_stCache.eBlendSrc = eSrc;
            gs_stCache.eBlendDst = eDst;
            M_GL(BlendFunc)(eSrc, eDst);
        }
    }

    M_CacheSet(iAlphaTest, p_stDraw->ulAlphaTestEnable != 0 &&
                           p_stDraw->ulAlphaFunc == GLI_D3DCMP_GREATEREQUAL,
               M_GL(Uniform1i)(gs_p_stProgram->iUAlphaTest, gs_stCache.iAlphaTest))
    M_CacheSet(xAlphaRef, (float)(p_stDraw->ulAlphaRef & 0xff) / 255.0f,
               M_GL(Uniform1f)(gs_p_stProgram->iUAlphaRef, gs_stCache.xAlphaRef))
    M_CacheSet(iColorOp, (GLint)p_stDraw->ulColorOp,
               M_GL(Uniform1i)(gs_p_stProgram->iUColorOp, gs_stCache.iColorOp))
    M_CacheSet(iAlphaOp, (GLint)p_stDraw->ulAlphaOp,
               M_GL(Uniform1i)(gs_p_stProgram->iUAlphaOp, gs_stCache.iAlphaOp))
    M_CacheSet(iFog, p_stDraw->ulFogEnable != 0,
               M_GL(Uniform1i)(gs_p_stProgram->iUFog, gs_stCache.iFog))
    M_CacheSet(ulFogColor, ulFog,
               M_GL(Uniform4f)(gs_p_stProgram->iUFogColor, (float)((ulFog >> 16) & 0xff) / 255.0f,
                               (float)((ulFog >> 8) & 0xff) / 255.0f, (float)(ulFog & 0xff) / 255.0f, 1.0f))

    M_CacheSet(iHasTexture, iHasTexture, M_GL(Uniform1i)(gs_p_stProgram->iUHasTexture, iHasTexture))
    if ( p_stDraw->p_stTexture != NULL )
    {
        long lAddress;

        M_CacheSet(uiTexture, p_stDraw->p_stTexture->uiName, M_GL(BindTexture)(GL_TEXTURE_2D, gs_stCache.uiTexture))
        lAddress = (long)((p_stDraw->ulAddressU << 8) | p_stDraw->ulAddressV);
        if ( p_stDraw->p_stTexture->lAddressMode != lAddress )
        {
            M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, fn_iWrapMode(p_stDraw->ulAddressU));
            M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, fn_iWrapMode(p_stDraw->ulAddressV));
            p_stDraw->p_stTexture->lAddressMode = lAddress;
        }
        M_CacheSet(iAlphaFormat, p_stDraw->p_stTexture->bAlphaFormat != 0,
                   M_GL(Uniform1i)(gs_p_stProgram->iUAlphaFormat, gs_stCache.iAlphaFormat))
        M_CacheSet(iColorKey, p_stDraw->ulColorKeyEnable != 0,
                   M_GL(Uniform1i)(gs_p_stProgram->iUColorKey, gs_stCache.iColorKey))
    }
    else
    {
        M_CacheSet(iColorKey, 0, M_GL(Uniform1i)(gs_p_stProgram->iUColorKey, 0))
    }
    gs_stCache.bValid = 1;
}

void __cdecl GLI_GL3_fn_vDrawPrimitive(DWORD ulType, DWORD ulVertexType, void *p_vVertices, DWORD ulCount, DWORD ulFlags)
{
    (void)ulVertexType;     /* always D3DFVF_TLVERTEX */
    (void)ulFlags;          /* clip / light flags: the vertices are transformed and lit */

    if ( gs_uiProgram == 0 || ulCount == 0 )
    {
        return;
    }
    /* kept back with the states it is drawn under; a full array is drawn first. A list holds at
       most 3,000 vertices (the device layer's staging buffer, GLI_STAGING_BUFFER_SIZE), so it
       always fits an empty array; the bound below only keeps the copy inside it. */
    if ( gs_lNbFrameVertices + (long)ulCount > C_lFrameVertices
         || (gs_lNbFrameDraws == C_lNbFrameDraws
             && (gs_bStatesChanged || gs_a_stFrameDraw[gs_lNbFrameDraws - 1].ulType != ulType)) )
    {
        GLI_fn_vFlushDraws(0);
    }
    if ( (long)ulCount > C_lFrameVertices )
    {
        ulCount = C_lFrameVertices;
    }
    if ( gs_lNbFrameDraws == 0 || gs_bStatesChanged || gs_a_stFrameDraw[gs_lNbFrameDraws - 1].ulType != ulType )
    {
        GLI_tdstGLDraw *p_stDraw = &gs_a_stFrameDraw[gs_lNbFrameDraws++];

        fn_vCaptureStates(p_stDraw);
        p_stDraw->ulType             = ulType;
        p_stDraw->lFirst             = gs_lNbFrameVertices;
        p_stDraw->lCount             = 0;
        gs_bStatesChanged = 0;
    }
    memcpy(gs_a_stFrameVertex + gs_lNbFrameVertices, p_vVertices, (size_t)ulCount * sizeof(GLI_tdstTLVertex));
    gs_lNbFrameVertices += (long)ulCount;
    gs_a_stFrameDraw[gs_lNbFrameDraws - 1].lCount += (long)ulCount;
}

/*
 ----------------------------------------------------------------------------------------
  Description : a resident element's draw (ogl_hw.c) under the PC branch's states: its
                per-draw data (p_ulData, ulBytes: the header, then the points and lights)
                into the ring, the element's vertices and 16-bit indices from its buffer
                at their offsets, culled as asked, inside the clip window; kept back with its
                states and staged data until GLI_fn_vFlushDraws (bCaster: a drawn actor's,
                which casts the actors' shadow; a4_xSphere, the element's bounding sphere, for
                the moving lights' maps). A morph's end element (uiEndBuffer, ulEndVertexOffset; 0: not one)
                has the start element's vertices in the same order, the ratio in the
                data. 0: not drawn (no element program, data too large), the PC branch
                draws it.
 ----------------------------------------------------------------------------------------
 */
long __cdecl GLI_GL3_fn_bDrawHwElement(GLuint uiBuffer, GLintptr ulVertexOffset, GLintptr ulIndexOffset, long lNbIndices,
                                   GLuint uiEndBuffer, GLintptr ulEndVertexOffset,
                                   uint32_t *p_ulData, GLsizeiptr ulBytes, GLsizeiptr ulHeaderBytes, long lCull,
                                   const float *a4_xClipWindow, const float *a4_xSphere, long bCaster)
{
    GLI_tdstGLHwDraw *p_stHwDraw;
    GLintptr ulOffset;
    long lLeft, lRight, lTop, lBottom;
    float xScaleX, xScaleY;

    if ( gs_uiProgram == 0 || gs_stHwProgram.uiProgram == 0 || ulBytes > gs_ulHwRingSize )
    {
        return 0;
    }
    /* the clip window, as the Vulkan driver's scissor (vk_draw.c), on GL's upward rows */
    xScaleX = (float)gs_lDrawableWidth / gs_xScreenWidth;
    xScaleY = (float)gs_lDrawableHeight / gs_xScreenHeight;
    lLeft = (long)SDL_ceilf((a4_xClipWindow[0] + 0.5f) * xScaleX - 0.5f);
    lRight = (long)SDL_ceilf((a4_xClipWindow[1] + 0.5f) * xScaleX - 0.5f);
    lTop = (long)SDL_ceilf((a4_xClipWindow[2] + 0.5f) * xScaleY - 0.5f);
    lBottom = (long)SDL_ceilf((a4_xClipWindow[3] + 0.5f) * xScaleY - 0.5f);
    if ( lLeft < 0 ) lLeft = 0;
    if ( lTop < 0 ) lTop = 0;
    if ( lRight > gs_lDrawableWidth ) lRight = gs_lDrawableWidth;
    if ( lBottom > gs_lDrawableHeight ) lBottom = gs_lDrawableHeight;
    if ( lRight <= lLeft || lBottom <= lTop )
    {
        return 1;
    }
    /* its data in the ring, the header at the uniform blocks' alignment, the points after it; a
       full ring or list draws the ones kept back first */
    ulOffset = (gs_ulHwRingUsed + gs_iHwRingAlign - 1) / gs_iHwRingAlign * gs_iHwRingAlign;
    if ( ulOffset + ulBytes > gs_ulHwRingSize || gs_lNbHwDraws == C_lNbHwDraws )
    {
        GLI_fn_vFlushDraws(0);
        if ( ulOffset + ulBytes > gs_ulHwRingSize )
        {
            /* a new store for the ring (the driver keeps the old one for the GPU) */
            M_GL(BindBuffer)(GL_UNIFORM_BUFFER, gs_uiHwRing);
            M_GL(BufferData)(GL_UNIFORM_BUFFER, gs_ulHwRingSize, NULL, GL_STREAM_DRAW);
            ulOffset = 0;
        }
    }
    if ( gs_lNbHwDraws == 0 )
    {
        gs_ulHwStageFirst = ulOffset;
    }
    gs_ulHwRingUsed = ulOffset + ulBytes;
    p_ulData[ulHeaderBytes / 4 - 2] = (uint32_t)((ulOffset + ulHeaderBytes) / 4);   /* v_Lights.z */
    memcpy((unsigned char *)gs_a_ulHwStage + ulOffset, p_ulData, (size_t)ulBytes);

    p_stHwDraw = &gs_a_stHwDraw[gs_lNbHwDraws++];
    fn_vCaptureStates(&p_stHwDraw->stStates);
    p_stHwDraw->lFrameDraw = gs_lNbFrameDraws;
    gs_bStatesChanged = 1;      /* the PC branch's next draw comes after it, not in the one before */
    p_stHwDraw->p_stProgram = &gs_stHwProgram;
    if ( gs_stHwPixelProgram.uiProgram != 0
         && GLD_PC_lGetQuality(GLD_PC_C_lQualityPixelLighting) == 1 )
    {
        p_stHwDraw->p_stProgram = &gs_stHwPixelProgram;
    }
    p_stHwDraw->uiBuffer = uiBuffer;
    p_stHwDraw->ulVertexOffset = ulVertexOffset;
    p_stHwDraw->uiEndBuffer = uiEndBuffer;
    p_stHwDraw->ulEndVertexOffset = ulEndVertexOffset;
    p_stHwDraw->ulIndexOffset = ulIndexOffset;
    p_stHwDraw->lNbIndices = lNbIndices;
    p_stHwDraw->ulDataOffset = ulOffset;
    p_stHwDraw->ulHeaderBytes = ulHeaderBytes;
    p_stHwDraw->lCull = lCull;
    p_stHwDraw->bCaster = bCaster;
    p_stHwDraw->uiCutTexture = 0;
    memcpy(p_stHwDraw->a4_xSphere, a4_xSphere, sizeof(p_stHwDraw->a4_xSphere));
    {
        /* a cut-out (alpha test, colour key) casts the texels the element shader keeps */
        if ( gs_p_stTexture != NULL && gs_p_stTexture->bAlphaFormat
             && (gs_a_ulRenderState[GLI_D3DRS_ALPHATESTENABLE] || gs_a_ulRenderState[GLI_D3DRS_COLORKEYENABLE]) )
        {
            p_stHwDraw->uiCutTexture = gs_p_stTexture->uiName;
            p_stHwDraw->xCutAlphaRef = 0.5f / 255.0f;
            if ( gs_a_ulRenderState[GLI_D3DRS_ALPHATESTENABLE]
                 && (float)(gs_a_ulRenderState[GLI_D3DRS_ALPHAREF] & 0xff) / 255.0f > p_stHwDraw->xCutAlphaRef )
            {
                p_stHwDraw->xCutAlphaRef = (float)(gs_a_ulRenderState[GLI_D3DRS_ALPHAREF] & 0xff) / 255.0f;
            }
        }
    }
    p_stHwDraw->a4_iScissor[0] = (GLint)lLeft;
    p_stHwDraw->a4_iScissor[1] = (GLint)(gs_lDrawableHeight - lBottom);
    p_stHwDraw->a4_iScissor[2] = (GLint)(lRight - lLeft);
    p_stHwDraw->a4_iScissor[3] = (GLint)(lBottom - lTop);
    return 1;
}

/* the GL states of the element draws unknown: the next one sets them all */
static void fn_vResetHwBound(GLI_tdstGLHwBound *p_stBound)
{
    p_stBound->p_stProgram = NULL;
    p_stBound->uiBuffer = 0;
    p_stBound->lCull = -1;
    p_stBound->a4_iScissor[0] = p_stBound->a4_iScissor[1] = -1;
    p_stBound->a4_iScissor[2] = p_stBound->a4_iScissor[3] = -1;
    /* FIX(BUGS.md#51) */
    p_stBound->lMorph = -1;
}

void __cdecl GLI_GL3_fn_vSetShadowView(const float *a16_xShadow)
{
    memcpy(gs_a16_xShadow, a16_xShadow, sizeof(gs_a16_xShadow));
}

void __cdecl GLI_GL3_fn_vSetPointShadows(const float *a_xLights, const float *a_xNear)
{
    memcpy(gs_a_a4_xPointShadow, a_xLights, sizeof(gs_a_a4_xPointShadow));
    memcpy(gs_a_xPointShadowNear, a_xNear, sizeof(gs_a_xPointShadowNear));
}

/* the moving lights' depth cubes and their target, made at the first map; 0 when GL cannot */
static long fn_bMakePointShadowMaps(void)
{
    long lLight, lFace;

    if ( gs_uiPointShadowFramebuffer != 0 )
    {
        return 1;
    }
    if ( gs_bPointShadowFailed )
    {
        return 0;
    }
    M_GL(GenTextures)(GLI_C_lHwNbPointShadows, gs_a_uiPointShadowMap);
    for ( lLight = 0 ; lLight < GLI_C_lHwNbPointShadows ; lLight++ )
    {
        M_GL(ActiveTexture)(GL_TEXTURE0 + C_lPointShadowUnit + lLight);    /* read there per pixel */
        M_GL(BindTexture)(GL_TEXTURE_CUBE_MAP, gs_a_uiPointShadowMap[lLight]);
        for ( lFace = 0 ; lFace < 6 ; lFace++ )
        {
            M_GL(TexImage2D)(GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)lFace, 0, GL_DEPTH_COMPONENT24,
                             C_lPointShadowSize, C_lPointShadowSize, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
        }
        /* compared and filtered (2 x 2 texels): a soft edge */
        M_GL(TexParameteri)(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        M_GL(TexParameteri)(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        M_GL(TexParameteri)(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        M_GL(TexParameteri)(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        M_GL(TexParameteri)(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        M_GL(TexParameteri)(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, 0);
        M_GL(TexParameteri)(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        M_GL(TexParameteri)(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    }
    M_GL(ActiveTexture)(GL_TEXTURE0);
    M_GL(GenFramebuffers)(1, &gs_uiPointShadowFramebuffer);
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiPointShadowFramebuffer);
    M_GL(FramebufferTexture2D)(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_CUBE_MAP_POSITIVE_X,
                               gs_a_uiPointShadowMap[0], 0);
    M_GL(DrawBuffer)(GL_NONE);
    M_GL(ReadBuffer)(GL_NONE);
    if ( M_GL(CheckFramebufferStatus)(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE )
    {
        SDL_Log("GliGL3: the moving lights' shadow maps' target is not complete: no such maps");
        M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
        M_GL(DeleteFramebuffers)(1, &gs_uiPointShadowFramebuffer);
        M_GL(DeleteTextures)(GLI_C_lHwNbPointShadows, gs_a_uiPointShadowMap);
        gs_uiPointShadowFramebuffer = 0;
        memset(gs_a_uiPointShadowMap, 0, sizeof(gs_a_uiPointShadowMap));
        gs_bPointShadowFailed = 1;
        return 0;
    }
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
    return 1;
}

/* the per-pixel program told which moving lights' maps it reads (far 0: none) */
static void fn_vSetPointShadowed(long bShadowed, const float *a_xLights)
{
    static const float a_xNone[GLI_C_lHwNbPointShadows * 4] = { 0.0f };

    if ( (!bShadowed && !gs_bPointShadowed) || gs_stHwPixelProgram.uiProgram == 0 )
    {
        return;
    }
    M_GL(UseProgram)(gs_stHwPixelProgram.uiProgram);
    M_GL(Uniform4fv)(M_GL(GetUniformLocation)(gs_stHwPixelProgram.uiProgram, "u_PointShadow"),
                     GLI_C_lHwNbPointShadows, bShadowed ? a_xLights : a_xNone);
    gs_p_stProgram = &gs_stHwShadowProgram;     /* the next draw selects its own */
    gs_stCache.bValid = 0;
    gs_bPointShadowed = bShadowed;
}

/* each moving light's map: per cube face, the element draws kept back whose bounding sphere
   may show in it within the light's far radius, both faces, the distance to the light; only with the per-pixel program
   (the map is read per pixel) */
static void fn_vDrawPointShadows(void)
{
    float a_a4_xLight[GLI_C_lHwNbPointShadows][4];
    float a16_xFace[16];
    GLuint uiBuffer = 0;
    GLuint uiCutTexture = 0;
    long lLight, lFace, i, bAny = 0;

    memcpy(a_a4_xLight, gs_a_a4_xPointShadow, sizeof(a_a4_xLight));
    for ( lLight = 0 ; lLight < GLI_C_lHwNbPointShadows ; lLight++ )
    {
        if ( a_a4_xLight[lLight][3] > GLI_C_xHwPointShadowNear )
        {
            bAny = 1;
        }
        else
        {
            a_a4_xLight[lLight][3] = 0.0f;
        }
    }
    if ( !bAny || gs_stHwShadowProgram.uiProgram == 0 || gs_stHwPixelProgram.uiProgram == 0 || gs_lNbHwDraws == 0
         || GLD_PC_lGetQuality(GLD_PC_C_lQualityPixelLighting) != 1 || !fn_bMakePointShadowMaps() )
    {
        fn_vSetPointShadowed(0, NULL);
        return;
    }
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiPointShadowFramebuffer);
    M_GL(Viewport)(0, 0, C_lPointShadowSize, C_lPointShadowSize);
    M_GL(UseProgram)(gs_stHwShadowProgram.uiProgram);
    M_GL(ActiveTexture)(GL_TEXTURE0);         /* the cut-outs' textures (u_Texture) */
    gs_p_stProgram = &gs_stHwShadowProgram;
    M_GL(Uniform1i)(gs_iUShadowCube, 1);
    M_GL(BindVertexArray)(gs_uiHwVertexArray);
    M_GL(Disable)(GL_SCISSOR_TEST);
#if !defined(PS4)
    M_GL(Disable)(GL_CLIP_DISTANCE0);
#endif
    M_GL(Disable)(GL_CULL_FACE);
    M_GL(Disable)(GL_BLEND);
    M_GL(Enable)(GL_DEPTH_TEST);
    M_GL(DepthFunc)(GL_LESS);
    M_GL(DepthMask)(GL_TRUE);
    M_GL(ColorMask)(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    M_GL(ClearDepth)(1.0);
    for ( lLight = 0 ; lLight < GLI_C_lHwNbPointShadows ; lLight++ )
    {
        if ( a_a4_xLight[lLight][3] <= 0.0f )
        {
            continue;
        }
        for ( i = 0 ; i < gs_lNbHwDraws ; i++ )
        {
            gs_a_ucPointShadowFaces[i] = (unsigned char)GLI_fn_ulHwSphereLightFaces(
                (const float *)((const unsigned char *)gs_a_ulHwStage + gs_a_stHwDraw[i].ulDataOffset),
                gs_a_stHwDraw[i].a4_xSphere, a_a4_xLight[lLight]);
        }
        M_GL(Uniform4fv)(gs_iUShadowPointLight, 1, a_a4_xLight[lLight]);
        M_GL(Uniform1f)(gs_iUShadowPointNear, gs_a_xPointShadowNear[lLight]);
        for ( lFace = 0 ; lFace < 6 ; lFace++ )
        {
            M_GL(FramebufferTexture2D)(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)lFace,
                                       gs_a_uiPointShadowMap[lLight], 0);
            M_GL(Clear)(GL_DEPTH_BUFFER_BIT);
            GLI_fn_vHwPointShadowFace(a_a4_xLight[lLight], lFace, a16_xFace);
            M_GL(UniformMatrix4fv)(gs_iUShadow, 1, GL_FALSE, a16_xFace);
            for ( i = 0 ; i < gs_lNbHwDraws ; i++ )
            {
                const GLI_tdstGLHwDraw *p_stHwDraw = &gs_a_stHwDraw[i];

                if ( (gs_a_ucPointShadowFaces[i] & (1u << lFace)) == 0 )
                {
                    continue;
                }
                fn_vDrawIntoShadow(p_stHwDraw, &uiBuffer, &uiCutTexture);
            }
        }
    }
    /* the frame's target again; every state the draws set is set again (the cache unknown) */
    M_GL(Uniform1i)(gs_iUShadowCube, 0);
    M_GL(Uniform4f)(gs_iUShadowPointLight, 0.0f, 0.0f, 0.0f, 0.0f);
    M_GL(DisableVertexAttribArray)(C_lAttribHwEndPosition);
    M_GL(ColorMask)(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
    M_GL(Viewport)(0, 0, gs_lDrawableWidth, gs_lDrawableHeight);
    gs_stCache.bValid = 0;
    fn_vSetPointShadowed(1, &a_a4_xLight[0][0]);
}

/* the elements' programs told whether the frame's draws read the map, and its view */
static void fn_vSetShadowed(long bShadowed, const float *a16_xShadow)
{
    GLI_tdstGLProgram *a_p_stProgram[2];
    long lProgram;

    if ( !bShadowed && !gs_bShadowed )
    {
        return;
    }
    a_p_stProgram[0] = &gs_stHwProgram;
    a_p_stProgram[1] = &gs_stHwPixelProgram;
    for ( lProgram = 0 ; lProgram < 2 ; lProgram++ )
    {
        GLuint uiProgram = a_p_stProgram[lProgram]->uiProgram;

        if ( uiProgram == 0 )
        {
            continue;
        }
        M_GL(UseProgram)(uiProgram);
        M_GL(Uniform1i)(M_GL(GetUniformLocation)(uiProgram, "u_Shadowed"), bShadowed ? 1 : 0);
        if ( bShadowed )
        {
            M_GL(UniformMatrix4fv)(M_GL(GetUniformLocation)(uiProgram, "u_Shadow"), 1, GL_FALSE, a16_xShadow);
            M_GL(Uniform4fv)(M_GL(GetUniformLocation)(uiProgram, "u_ShadowRects"), (GLsizei)gs_lNbShadowRects,
                             &gs_a4_xShadowRect[0][0]);
            M_GL(Uniform1i)(M_GL(GetUniformLocation)(uiProgram, "u_NbShadowRects"), (GLint)gs_lNbShadowRects);
        }
    }
    gs_p_stProgram = &gs_stHwShadowProgram;     /* the next draw selects its own */
    gs_stCache.bValid = 0;
    gs_bShadowed = bShadowed;
}

/* the shadow map's depth texture and its target, made at the first map; 0 when GL cannot */
static long fn_bMakeShadowMap(void)
{
    if ( gs_uiShadowFramebuffer != 0 )
    {
        return 1;
    }
    if ( gs_bShadowMapFailed )
    {
        return 0;
    }
    M_GL(GenTextures)(1, &gs_uiShadowMap);
    M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiShadowMap);
    M_GL(TexImage2D)(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, C_lShadowMapSize, C_lShadowMapSize, 0,
                     GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    M_GL(BindTexture)(GL_TEXTURE_2D, 0);
    gs_p_stTexture = NULL;
    gs_stCache.bValid = 0;
    M_GL(GenFramebuffers)(1, &gs_uiShadowFramebuffer);
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiShadowFramebuffer);
    M_GL(FramebufferTexture2D)(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, gs_uiShadowMap, 0);
    M_GL(ActiveTexture)(GL_TEXTURE0 + C_lShadowMapUnit);  /* read there by the elements' shaders */
    M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiShadowMap);
    M_GL(ActiveTexture)(GL_TEXTURE0);
    M_GL(DrawBuffer)(GL_NONE);
    M_GL(ReadBuffer)(GL_NONE);
    if ( M_GL(CheckFramebufferStatus)(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE )
    {
        SDL_Log("GliGL3: the shadow map's target is not complete: no shadow map");
        M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
        M_GL(DeleteFramebuffers)(1, &gs_uiShadowFramebuffer);
        M_GL(DeleteTextures)(1, &gs_uiShadowMap);
        gs_uiShadowFramebuffer = gs_uiShadowMap = 0;
        gs_bShadowMapFailed = 1;
        return 0;
    }
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
    return 1;
}

/* an element draw kept back drawn into the bound shadow target with the shadow program (its
   data, vertices, a cut-out's texture; the buffer and texture bound last kept) */
static void fn_vDrawIntoShadow(const GLI_tdstGLHwDraw *p_stHwDraw, GLuint *p_uiBuffer, GLuint *p_uiCutTexture)
{
    M_GL(BindBufferRange)(GL_UNIFORM_BUFFER, 0, gs_uiHwRing, p_stHwDraw->ulDataOffset, p_stHwDraw->ulHeaderBytes);
    if ( p_stHwDraw->uiEndBuffer != 0 )
    {
        M_GL(EnableVertexAttribArray)(C_lAttribHwEndPosition);
        M_GL(BindBuffer)(GL_ARRAY_BUFFER, p_stHwDraw->uiEndBuffer);
        M_GL(VertexAttribPointer)(C_lAttribHwEndPosition, 3, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                                  (const void *)(p_stHwDraw->ulEndVertexOffset + 0));
    }
    else
    {
        M_GL(DisableVertexAttribArray)(C_lAttribHwEndPosition);
    }
    M_GL(BindBuffer)(GL_ARRAY_BUFFER, p_stHwDraw->uiBuffer);
    M_GL(VertexAttribPointer)(C_lAttribHwPosition, 3, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                              (const void *)(p_stHwDraw->ulVertexOffset + 0));
    M_GL(VertexAttribPointer)(C_lAttribHwUV, 2, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                              (const void *)(p_stHwDraw->ulVertexOffset + 24));
    if ( p_stHwDraw->uiCutTexture != *p_uiCutTexture )
    {
        *p_uiCutTexture = p_stHwDraw->uiCutTexture;
        if ( *p_uiCutTexture != 0 )
        {
            M_GL(BindTexture)(GL_TEXTURE_2D, *p_uiCutTexture);
        }
    }
    M_GL(Uniform1f)(gs_iUShadowAlphaRef, *p_uiCutTexture != 0 ? p_stHwDraw->xCutAlphaRef : -1.0f);
    if ( p_stHwDraw->uiBuffer != *p_uiBuffer )
    {
        *p_uiBuffer = p_stHwDraw->uiBuffer;
        M_GL(BindBuffer)(GL_ELEMENT_ARRAY_BUFFER, *p_uiBuffer);
    }
    M_GL(DrawElements)(GL_TRIANGLES, (GLsizei)p_stHwDraw->lNbIndices, GL_UNSIGNED_SHORT,
                       (const void *)p_stHwDraw->ulIndexOffset);
#if defined(USE_PROFILER)
    gs_lNbDraws++;
    gs_lNbVertices += p_stHwDraw->lNbIndices;
#endif /* USE_PROFILER */
}

/* the element draws kept back that are casters drawn into the shadow map, from the frame's
   view: nearest depth (0 above, 1 below), both faces; the view's centre moved to whole texels,
   so that a still caster keeps its texels while the main actor moves */
static void fn_vDrawShadowMap(void)
{
    float a16_xShadow[16];
    GLuint uiBuffer = 0;
    GLuint uiCutTexture = 0;
    long i;

    if ( gs_stHwShadowProgram.uiProgram == 0 || gs_a16_xShadow[15] == 0.0f || gs_lNbHwDraws == 0 )
    {
        fn_vSetShadowed(0, NULL);
        return;
    }
    for ( i = 0 ; i < gs_lNbHwDraws && !gs_a_stHwDraw[i].bCaster ; i++ )
    {
    }
    if ( i == gs_lNbHwDraws || !fn_bMakeShadowMap() )
    {
        fn_vSetShadowed(0, NULL);
        return;
    }
    memcpy(a16_xShadow, gs_a16_xShadow, sizeof(a16_xShadow));
    GLI_fn_vHwSnapShadowView(a16_xShadow);

    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiShadowFramebuffer);
    M_GL(Viewport)(0, 0, C_lShadowMapSize, C_lShadowMapSize);
    M_GL(UseProgram)(gs_stHwShadowProgram.uiProgram);
    M_GL(ActiveTexture)(GL_TEXTURE0);         /* the cut-outs' textures (u_Texture) */
    gs_p_stProgram = &gs_stHwShadowProgram;
    M_GL(UniformMatrix4fv)(gs_iUShadow, 1, GL_FALSE, a16_xShadow);
    M_GL(Uniform1i)(gs_iUShadowCube, 0);
    M_GL(Uniform4f)(gs_iUShadowPointLight, 0.0f, 0.0f, 0.0f, 0.0f);
    M_GL(BindVertexArray)(gs_uiHwVertexArray);
    M_GL(Disable)(GL_SCISSOR_TEST);
#if !defined(PS4)
    M_GL(Disable)(GL_CLIP_DISTANCE0);
#endif
    M_GL(Disable)(GL_CULL_FACE);
    M_GL(Disable)(GL_BLEND);
    M_GL(Enable)(GL_DEPTH_TEST);
    M_GL(DepthFunc)(GL_LESS);
    M_GL(DepthMask)(GL_TRUE);
    M_GL(ColorMask)(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    M_GL(Enable)(GL_POLYGON_OFFSET_FILL);      /* steep faces kept off the points they cover */
    M_GL(PolygonOffset)(2.0f, 4.0f);
    gs_lNbShadowRects = 0;
    M_GL(ClearDepth)(1.0);
    M_GL(Clear)(GL_DEPTH_BUFFER_BIT);
    for ( ; i < gs_lNbHwDraws ; i++ )
    {
        GLI_tdstGLHwDraw *p_stHwDraw = &gs_a_stHwDraw[i];

        if ( !p_stHwDraw->bCaster )
        {
            continue;
        }
        fn_vDrawIntoShadow(p_stHwDraw, &uiBuffer, &uiCutTexture);
        gs_lNbShadowRects = GLI_fn_lHwAddShadowRect(gs_a4_xShadowRect, gs_lNbShadowRects,
                                                    (const float *)((const unsigned char *)gs_a_ulHwStage
                                                                    + p_stHwDraw->ulDataOffset),
                                                    p_stHwDraw->a4_xSphere, a16_xShadow);
    }
    /* the frame's target again; every state the draws set is set again (the cache unknown) */
    M_GL(DisableVertexAttribArray)(C_lAttribHwEndPosition);
    M_GL(ColorMask)(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    M_GL(Disable)(GL_POLYGON_OFFSET_FILL);
    M_GL(BindFramebuffer)(GL_FRAMEBUFFER, gs_uiTargetFramebuffer);
    M_GL(Viewport)(0, 0, gs_lDrawableWidth, gs_lDrawableHeight);
    gs_stCache.bValid = 0;
    fn_vSetShadowed(1, a16_xShadow);
}

/* the element draws' staged data in one upload */
static void fn_vUploadHwDraws(void)
{
    if ( gs_lNbHwDraws == 0 )
    {
        return;
    }
    M_GL(BindBuffer)(GL_UNIFORM_BUFFER, gs_uiHwRing);
    M_GL(BufferSubData)(GL_UNIFORM_BUFFER, gs_ulHwStageFirst, gs_ulHwRingUsed - gs_ulHwStageFirst,
                        (unsigned char *)gs_a_ulHwStage + gs_ulHwStageFirst);
#if defined(PS4)
    if ( gs_uiHwPoints4 != 0 && gs_ulHwRingUsed > gs_ulHwStageFirst )
    {
        /* 1024 RGBA32UI texels per row = 16384 (1 << 14) bytes per row */
        GLint lFirstRow = (GLint)(gs_ulHwStageFirst >> 14);
        GLint lLastRow  = (GLint)((gs_ulHwRingUsed - 1) >> 14);
        GLsizei lNbRows = (GLsizei)(lLastRow - lFirstRow + 1);

        M_GL(ActiveTexture)(GL_TEXTURE0 + C_lHwPoints4Unit);
        M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiHwPoints4);
        M_GL(TexSubImage2D)(GL_TEXTURE_2D, 0, 0, lFirstRow, 1024, lNbRows,
                            GL_RGBA_INTEGER, GL_UNSIGNED_INT,
                            (const unsigned char *)gs_a_ulHwStage + ((size_t)lFirstRow << 14));
        M_GL(ActiveTexture)(GL_TEXTURE0);
    }
#endif /* PS4 */
}

/* an element draw kept back, under its states, culled as asked, inside its clip window; the
   GL states it sets that the last one set already are left (p_stBound) */
static void fn_vDrawHwDraw(const GLI_tdstGLHwDraw *p_stHwDraw, GLI_tdstGLHwBound *p_stBound)
{
    GLintptr ulVertexOffset = p_stHwDraw->ulVertexOffset;

    if ( p_stHwDraw->p_stProgram != p_stBound->p_stProgram )
    {
        p_stBound->p_stProgram = p_stHwDraw->p_stProgram;
        fn_vSelectProgram(p_stBound->p_stProgram);
        M_GL(Uniform2f)(p_stBound->p_stProgram->iUScreenSize, gs_xScreenWidth, gs_xScreenHeight);
    }
    fn_vApplyStates(&p_stHwDraw->stStates);
    if ( p_stHwDraw->lCull != p_stBound->lCull )
    {
        p_stBound->lCull = p_stHwDraw->lCull;
        if ( p_stHwDraw->lCull == GLI_C_lHwCullNone )
        {
            M_GL(Disable)(GL_CULL_FACE);
        }
        else
        {
            /* GL's window rows go up, Vulkan's down: counter-clockwise front faces in both
               are the same faces (vk_draw.c) */
            M_GL(Enable)(GL_CULL_FACE);
            M_GL(CullFace)(p_stHwDraw->lCull == GLI_C_lHwCullNegative ? GL_BACK : GL_FRONT);
        }
    }
    if ( memcmp(p_stHwDraw->a4_iScissor, p_stBound->a4_iScissor, sizeof(p_stBound->a4_iScissor)) != 0 )
    {
        memcpy(p_stBound->a4_iScissor, p_stHwDraw->a4_iScissor, sizeof(p_stBound->a4_iScissor));
        M_GL(Scissor)(p_stHwDraw->a4_iScissor[0], p_stHwDraw->a4_iScissor[1], p_stHwDraw->a4_iScissor[2],
                      p_stHwDraw->a4_iScissor[3]);
    }
    M_GL(BindBufferRange)(GL_UNIFORM_BUFFER, 0, gs_uiHwRing, p_stHwDraw->ulDataOffset, p_stHwDraw->ulHeaderBytes);

    /* a morph's end element's points and normals (the start's vertex order) */
    if ( p_stHwDraw->uiEndBuffer != 0 )
    {
        if ( p_stBound->lMorph != 1 )
        {
            p_stBound->lMorph = 1;
            M_GL(EnableVertexAttribArray)(C_lAttribHwEndPosition);
            M_GL(EnableVertexAttribArray)(C_lAttribHwEndNormal);
        }
        M_GL(BindBuffer)(GL_ARRAY_BUFFER, p_stHwDraw->uiEndBuffer);
        M_GL(VertexAttribPointer)(C_lAttribHwEndPosition, 3, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                                  (const void *)(p_stHwDraw->ulEndVertexOffset + 0));
        M_GL(VertexAttribPointer)(C_lAttribHwEndNormal, 3, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                                  (const void *)(p_stHwDraw->ulEndVertexOffset + 12));
    }
    else if ( p_stBound->lMorph != 0 )
    {
        p_stBound->lMorph = 0;
        M_GL(DisableVertexAttribArray)(C_lAttribHwEndPosition);
        M_GL(DisableVertexAttribArray)(C_lAttribHwEndNormal);
    }
    /* the element's vertices at their offset (a base vertex per draw, from one set of
       vertex attributes per chunk, drew nothing on an Intel UHD 620) */
    M_GL(BindBuffer)(GL_ARRAY_BUFFER, p_stHwDraw->uiBuffer);
    M_GL(VertexAttribPointer)(C_lAttribHwPosition, 3, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                              (const void *)(ulVertexOffset + 0));
    M_GL(VertexAttribPointer)(C_lAttribHwNormal, 3, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                              (const void *)(ulVertexOffset + 12));
    M_GL(VertexAttribPointer)(C_lAttribHwUV, 2, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                              (const void *)(ulVertexOffset + 24));
    M_GL(VertexAttribPointer)(C_lAttribHwTangent, 4, GL_FLOAT, GL_FALSE, (GLsizei)GLI_C_ulHwVertexBytes,
                              (const void *)(ulVertexOffset + 32));
    M_GL(VertexAttribIPointer)(C_lAttribHwPoint, 1, GL_UNSIGNED_INT, (GLsizei)GLI_C_ulHwVertexBytes,
                               (const void *)(ulVertexOffset + 48));
    if ( p_stHwDraw->uiBuffer != p_stBound->uiBuffer )
    {
        p_stBound->uiBuffer = p_stHwDraw->uiBuffer;
        M_GL(BindBuffer)(GL_ELEMENT_ARRAY_BUFFER, p_stBound->uiBuffer);
    }
    M_GL(DrawElements)(GL_TRIANGLES, (GLsizei)p_stHwDraw->lNbIndices, GL_UNSIGNED_SHORT,
                       (const void *)p_stHwDraw->ulIndexOffset);
#if defined(USE_PROFILER)
    gs_lNbDraws++;
    gs_lNbVertices += p_stHwDraw->lNbIndices;
#endif /* USE_PROFILER */
}

static void fn_vCloseHwRenderer(void)
{
    if ( gs_stHwProgram.uiProgram != 0 )
    {
        M_GL(DeleteProgram)(gs_stHwProgram.uiProgram);
    }
    if ( gs_stHwPixelProgram.uiProgram != 0 )
    {
        M_GL(DeleteProgram)(gs_stHwPixelProgram.uiProgram);
    }
    if ( gs_stHwShadowProgram.uiProgram != 0 )
    {
        M_GL(DeleteProgram)(gs_stHwShadowProgram.uiProgram);
    }
    if ( gs_uiShadowFramebuffer != 0 )
    {
        M_GL(DeleteFramebuffers)(1, &gs_uiShadowFramebuffer);
    }
    if ( gs_uiShadowMap != 0 )
    {
        M_GL(DeleteTextures)(1, &gs_uiShadowMap);
    }
    gs_uiShadowFramebuffer = gs_uiShadowMap = 0;
    gs_bShadowMapFailed = 0;
    gs_bShadowed = 0;
    gs_iUShadow = -1;
    gs_iUShadowAlphaRef = -1;
    gs_iUShadowCube = gs_iUShadowPointLight = gs_iUShadowPointNear = -1;
    if ( gs_uiPointShadowFramebuffer != 0 )
    {
        M_GL(DeleteFramebuffers)(1, &gs_uiPointShadowFramebuffer);
        M_GL(DeleteTextures)(GLI_C_lHwNbPointShadows, gs_a_uiPointShadowMap);
    }
    gs_uiPointShadowFramebuffer = 0;
    memset(gs_a_uiPointShadowMap, 0, sizeof(gs_a_uiPointShadowMap));
    gs_bPointShadowFailed = 0;
    gs_bPointShadowed = 0;
    if ( gs_uiHwVertexArray != 0 )
    {
        M_GL(DeleteVertexArrays)(1, &gs_uiHwVertexArray);
    }
    if ( gs_uiHwPoints != 0 )
    {
        M_GL(DeleteTextures)(1, &gs_uiHwPoints);
    }
    if ( gs_uiHwPoints4 != 0 )
    {
        M_GL(DeleteTextures)(1, &gs_uiHwPoints4);
    }
    if ( gs_uiHwRing != 0 )
    {
        M_GL(DeleteBuffers)(1, &gs_uiHwRing);
    }
    memset(&gs_stHwProgram, 0, sizeof(gs_stHwProgram));
    memset(&gs_stHwPixelProgram, 0, sizeof(gs_stHwPixelProgram));
    memset(&gs_stHwShadowProgram, 0, sizeof(gs_stHwShadowProgram));
    gs_uiHwVertexArray = gs_uiHwPoints = gs_uiHwPoints4 = gs_uiHwRing = 0;
    gs_ulHwRingSize = gs_ulHwRingUsed = 0;
}

/*
 ----------------------------------------------------------------------------------------
  Description : clear of the whole target (Direct3D 6: viewport Clear2 on the client
                rect). The colour comes as 0x00BBGGRR; Z clears to 0 (GEQUAL test).
                GL clears respect the depth mask: it is opened for the clear.
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_GL3_fn_vClearBuffers(long bZBuffer, long bColor, unsigned long ulColor)
{
    GLbitfield ulMask = 0;

    if ( gs_uiProgram == 0 )
    {
        return;
    }
    GLI_fn_vFlushDraws(0);
    fn_vSelectProgram(&gs_stTLProgram);     /* no scissor on the clear */
    if ( bZBuffer )
    {
        gs_stCache.bDepthMask = GL_TRUE;    /* opened below for the Z clear; the cache follows */
    }
    if ( bColor )
    {
        M_GL(ClearColor)((float)(ulColor & 0xff) / 255.0f, (float)((ulColor >> 8) & 0xff) / 255.0f,
                         (float)((ulColor >> 16) & 0xff) / 255.0f, 1.0f);
        ulMask |= GL_COLOR_BUFFER_BIT;
    }
    if ( bZBuffer )
    {
        M_GL(DepthMask)(GL_TRUE);
        M_GL(ClearDepth)(0.0);
        ulMask |= GL_DEPTH_BUFFER_BIT;
    }
    if ( ulMask != 0 )
    {
        M_GL(Clear)(ulMask);
    }
}

/* the bound bitmap texture drawn over the rectangle (inclusive corners) of the screen */
static void fn_vDrawBitmapQuad(long lLeft, long lTop, long lRight, long lBottom)
{
    GLI_tdstTLVertex a_stQuad[6];
    float xL = (float)lLeft - 0.5f, xT = (float)lTop - 0.5f;
    float xR = (float)lRight + 0.5f, xB = (float)lBottom + 0.5f;
    float xU1 = 1.0f, xV1 = 1.0f;
    long i;

#if defined(PS4)
    if ( GLI_g_bPS4ES2Mode && gs_lPS4BitmapPotW > 0 && gs_lPS4BitmapPotH > 0 )
    {
        xU1 = (float)gs_lPS4BitmapSrcW / (float)gs_lPS4BitmapPotW;
        xV1 = (float)gs_lPS4BitmapSrcH / (float)gs_lPS4BitmapPotH;
    }
#endif /* PS4 */

    fn_vSelectProgram(&gs_stTLProgram);
    memset(a_stQuad, 0, sizeof(a_stQuad));
    for ( i = 0 ; i < 6 ; i++ )
    {
        a_stQuad[i].rhw = 1.0f;
        a_stQuad[i].color = 0xffffffffu;
        a_stQuad[i].specular = 0xff000000u;
    }
    a_stQuad[0].sx = xL; a_stQuad[0].sy = xT; a_stQuad[0].tu = 0.0f; a_stQuad[0].tv = 0.0f;
    a_stQuad[1].sx = xR; a_stQuad[1].sy = xT; a_stQuad[1].tu = xU1;  a_stQuad[1].tv = 0.0f;
    a_stQuad[2].sx = xR; a_stQuad[2].sy = xB; a_stQuad[2].tu = xU1;  a_stQuad[2].tv = xV1;
    a_stQuad[3] = a_stQuad[0];
    a_stQuad[4] = a_stQuad[2];
    a_stQuad[5].sx = xL; a_stQuad[5].sy = xB; a_stQuad[5].tu = 0.0f; a_stQuad[5].tv = xV1;

    M_GL(Disable)(GL_DEPTH_TEST);
    M_GL(Disable)(GL_BLEND);
    M_GL(Disable)(GL_SCISSOR_TEST);
    M_GL(Disable)(GL_CULL_FACE);
    M_GL(DepthMask)(GL_FALSE);
    M_GL(Viewport)(0, 0, (GLsizei)gs_lDrawableWidth, (GLsizei)gs_lDrawableHeight);
    M_GL(Uniform2f)(gs_p_stProgram->iUScreenSize, gs_xScreenWidth, gs_xScreenHeight);
    M_GL(Uniform1i)(gs_p_stProgram->iUTexture, 0);
    M_GL(Uniform1i)(gs_p_stProgram->iUHasTexture, 1);
    M_GL(Uniform1i)(gs_p_stProgram->iUAlphaFormat, 0);
    M_GL(Uniform1i)(gs_p_stProgram->iUColorOp, GLI_D3DTOP_SELECTARG1);
    M_GL(Uniform1i)(gs_p_stProgram->iUAlphaOp, GLI_D3DTOP_SELECTARG1);
    M_GL(Uniform1i)(gs_p_stProgram->iUColorKey, 0);
    M_GL(Uniform1i)(gs_p_stProgram->iUAlphaTest, 0);
    M_GL(Uniform1i)(gs_p_stProgram->iUFog, 0);
    M_GL(BindBuffer)(GL_ARRAY_BUFFER, gs_uiVertexBuffer);
    M_GL(BufferData)(GL_ARRAY_BUFFER, sizeof(a_stQuad), a_stQuad, GL_STREAM_DRAW);
#if defined(PS4)
    if ( GLI_g_bPS4ES2Mode )
    {
        fn_vBindTLVertexAttribs();
    }
#endif
    M_GL(DrawArrays)(GL_TRIANGLES, 0, 6);
    gs_stCache.bValid = 0;
    /* the device states are applied again before the next draw (fn_vApplyStates) */
    if ( gs_p_stTexture != NULL )
    {
        gs_p_stTexture->lAddressMode = -1;
    }
}

/*
 ----------------------------------------------------------------------------------------
  Description : a 32-bit bitmap (bytes R, G, B, A) drawn over the rectangle (inclusive
                corners) of the screen, outside of the device states (the Direct3D 6
                driver writes such bitmaps into the back buffer directly)
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_GL3_fn_vDrawBitmap(const unsigned int *p_ulRGBA, long lWidth, long lHeight,
                                long lLeft, long lTop, long lRight, long lBottom)
{
    if ( gs_uiProgram == 0 )
    {
        return;
    }
    GLI_fn_vFlushDraws(1);
    M_GL(ActiveTexture)(GL_TEXTURE0);
    M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiBitmapTexture);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#if defined(PS4)
    if ( GLI_g_bPS4ES2Mode )
    {
        /* Allocate power-of-two backing storage in ES 2.0 so Piglet never rejects
           1920x1080 NPOT loading screens, then sub-upload the exact bitmap rect. */
        long lPotW = 1, lPotH = 1;
        while ( lPotW < lWidth )  lPotW <<= 1;
        while ( lPotH < lHeight ) lPotH <<= 1;
        if ( lPotW != gs_lPS4BitmapPotW || lPotH != gs_lPS4BitmapPotH )
        {
            M_GL(TexImage2D)(GL_TEXTURE_2D, 0, GL_RGBA, lPotW, lPotH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            gs_lPS4BitmapPotW = lPotW;
            gs_lPS4BitmapPotH = lPotH;
        }
        gs_lPS4BitmapSrcW = lWidth;
        gs_lPS4BitmapSrcH = lHeight;
        M_GL(TexSubImage2D)(GL_TEXTURE_2D, 0, 0, 0, lWidth, lHeight, GL_RGBA, GL_UNSIGNED_BYTE, p_ulRGBA);
    }
    else
    {
        M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        M_GL(TexImage2D)(GL_TEXTURE_2D, 0, GL_RGBA8, lWidth, lHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, p_ulRGBA);
    }
#else
    M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    M_GL(TexImage2D)(GL_TEXTURE_2D, 0, GL_RGBA8, lWidth, lHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, p_ulRGBA);
#endif /* PS4 */
    gs_lBitmapWidth = lWidth;
    gs_lBitmapHeight = lHeight;
    fn_vDrawBitmapQuad(lLeft, lTop, lRight, lBottom);
}

/*
 ----------------------------------------------------------------------------------------
  Description : the bitmap last drawn by GLI_GL3_fn_vDrawBitmap drawn again with the rows
                lFirstRow to lFirstRow + lNbRows - 1 replaced (p_ulRows: those rows, as
                GLI_GL3_fn_vDrawBitmap takes them; no row: the same bitmap). Returns 0 and
                draws nothing when the bitmap texture does not hold a bitmap of that size
                (none drawn yet, or the renderer was opened again): then the whole bitmap
                goes through GLI_GL3_fn_vDrawBitmap.
 ----------------------------------------------------------------------------------------
 */
long __cdecl GLI_GL3_fn_bDrawBitmapRows(const unsigned int *p_ulRows, long lWidth, long lHeight,
                                    long lFirstRow, long lNbRows,
                                    long lLeft, long lTop, long lRight, long lBottom)
{
    if ( gs_uiProgram == 0 || gs_lBitmapWidth != lWidth || gs_lBitmapHeight != lHeight )
    {
        return 0;
    }
    GLI_fn_vFlushDraws(1);
    M_GL(ActiveTexture)(GL_TEXTURE0);
    M_GL(BindTexture)(GL_TEXTURE_2D, gs_uiBitmapTexture);
    if ( lNbRows > 0 )
    {
        M_GL(TexSubImage2D)(GL_TEXTURE_2D, 0, 0, lFirstRow, lWidth, lNbRows, GL_RGBA, GL_UNSIGNED_BYTE,
                            p_ulRows);
    }
    fn_vDrawBitmapQuad(lLeft, lTop, lRight, lBottom);
    return 1;
}

#if defined(PS4)
/* ---- Procedural PlayStation DualShock 4 button icons (64x64 anti-aliased RGBA) ---- */
#define C_lPadIconSize  64
#define C_lNbPadIcons   12

static GLuint gs_a_uiPadIconTex[C_lNbPadIcons];
static int    gs_bPadIconsReady = 0;

static float fn_fPadClamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

static float fn_fPadSmooth(float e0, float e1, float x)
{
    float t = fn_fPadClamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

static float fn_fPadDistSeg(float px, float py, float ax, float ay, float bx, float by)
{
    float vx = bx - ax, vy = by - ay;
    float wx = px - ax, wy = py - ay;
    float c1 = vx * wx + vy * wy;
    float c2 = vx * vx + vy * vy;
    float t  = (c2 > 0.0f) ? fn_fPadClamp01(c1 / c2) : 0.0f;
    float dx = px - (ax + t * vx);
    float dy = py - (ay + t * vy);
    return sqrtf(dx * dx + dy * dy);
}

static float fn_fPadDistRoundBox(float px, float py, float hx, float hy, float r)
{
    float qx = fabsf(px) - hx + r;
    float qy = fabsf(py) - hy + r;
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float inside = qx > qy ? qx : qy;
    if ( inside > 0.0f ) inside = 0.0f;
    return sqrtf(ox * ox + oy * oy) + inside - r;
}

static void fn_vPadBlendPx(unsigned char *p_ucBuf, int x, int y,
                           float r, float g, float b, float a)
{
    int idx;
    float da, oa;
    if ( x < 0 || x >= C_lPadIconSize || y < 0 || y >= C_lPadIconSize || a <= 0.0f )
        return;
    a = fn_fPadClamp01(a);
    idx = (y * C_lPadIconSize + x) * 4;
    da = (float)p_ucBuf[idx + 3] / 255.0f;
    oa = a + da * (1.0f - a);
    if ( oa > 0.0f )
    {
        float dr = (float)p_ucBuf[idx + 0] / 255.0f;
        float dg = (float)p_ucBuf[idx + 1] / 255.0f;
        float db = (float)p_ucBuf[idx + 2] / 255.0f;
        p_ucBuf[idx + 0] = (unsigned char)(fn_fPadClamp01((r * a + dr * da * (1.0f - a)) / oa) * 255.0f + 0.5f);
        p_ucBuf[idx + 1] = (unsigned char)(fn_fPadClamp01((g * a + dg * da * (1.0f - a)) / oa) * 255.0f + 0.5f);
        p_ucBuf[idx + 2] = (unsigned char)(fn_fPadClamp01((b * a + db * da * (1.0f - a)) / oa) * 255.0f + 0.5f);
        p_ucBuf[idx + 3] = (unsigned char)(fn_fPadClamp01(oa) * 255.0f + 0.5f);
    }
}

/* 5x7 crisp bitmap font rows for shoulder/trigger/system button labels */
static const unsigned char *fn_p_ucPadGlyph(char c)
{
    static const unsigned char g_L[7] = { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F };
    static const unsigned char g_R[7] = { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 };
    static const unsigned char g_1[7] = { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E };
    static const unsigned char g_2[7] = { 0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F };
    static const unsigned char g_3[7] = { 0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E };
    static const unsigned char g_O[7] = { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E };
    static const unsigned char g_P[7] = { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 };
    static const unsigned char g_T[7] = { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 };
    static const unsigned char g_A[7] = { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 };
    static const unsigned char g_D[7] = { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E };
    switch ( c )
    {
    case 'L': return g_L; case 'R': return g_R; case '1': return g_1;
    case '2': return g_2; case '3': return g_3; case 'O': return g_O;
    case 'P': return g_P; case 'T': return g_T; case 'A': return g_A;
    case 'D': return g_D; default:  return NULL;
    }
}

static void fn_vDrawPadLabel(unsigned char *p_ucBuf, const char *szLabel, int iScale)
{
    int iLen = (int)strlen(szLabel);
    int iGlyphW = 5 * iScale;
    int iGap    = iScale;
    int iTotalW = iLen * iGlyphW + (iLen - 1) * iGap;
    int iStartX = (C_lPadIconSize - iTotalW) / 2;
    int iStartY = (C_lPadIconSize - 7 * iScale) / 2;
    int i, row, col, sy, sx;

    for ( i = 0; i < iLen; i++ )
    {
        const unsigned char *p_ucRows = fn_p_ucPadGlyph(szLabel[i]);
        if ( p_ucRows == NULL ) continue;
        for ( row = 0; row < 7; row++ )
        {
            for ( col = 0; col < 5; col++ )
            {
                if ( (p_ucRows[row] & (1 << (4 - col))) == 0 ) continue;
                for ( sy = 0; sy < iScale; sy++ )
                {
                    for ( sx = 0; sx < iScale; sx++ )
                    {
                        fn_vPadBlendPx(p_ucBuf,
                                       iStartX + i * (iGlyphW + iGap) + col * iScale + sx,
                                       iStartY + row * iScale + sy,
                                       0.96f, 0.97f, 1.0f, 1.0f);
                    }
                }
            }
        }
    }
}

static int fn_iPadIconIndex(int iCode)
{
    switch ( iCode )
    {
    case 'X': case 'x': return 0;  /* Cross */
    case 'O': case 'o': return 1;  /* Circle */
    case 'S': case 's': return 2;  /* Square */
    case 'T': case 't': return 3;  /* Triangle */
    case '1':           return 4;  /* L1 */
    case '2':           return 5;  /* R1 */
    case '3':           return 6;  /* L2 */
    case '4':           return 7;  /* R2 */
    case '5':           return 8;  /* L3 */
    case '6':           return 9;  /* R3 */
    case 'P': case 'p': return 10; /* Options */
    case 'D': case 'd': return 11; /* Touchpad */
    default:            return -1;
    }
}

static void fn_vBuildPadIconTextures(void)
{
    unsigned char a_ucBuf[C_lPadIconSize * C_lPadIconSize * 4];
    int iIcon, x, y;

    if ( gs_bPadIconsReady )
        return;

    M_GL(GenTextures)(C_lNbPadIcons, gs_a_uiPadIconTex);
    for ( iIcon = 0; iIcon < C_lNbPadIcons; iIcon++ )
    {
        memset(a_ucBuf, 0, sizeof(a_ucBuf));
        for ( y = 0; y < C_lPadIconSize; y++ )
        {
            for ( x = 0; x < C_lPadIconSize; x++ )
            {
                float px = ((float)x + 0.5f) - (float)C_lPadIconSize * 0.5f;
                float py = ((float)y + 0.5f) - (float)C_lPadIconSize * 0.5f;
                float dBg, dSym = 999.0f;
                float bgA, rimA, symA;
                float rr = 0.72f, rg = 0.76f, rb = 0.84f;
                float sr = 1.0f,  sg = 1.0f,  sb = 1.0f;

                if ( iIcon <= 3 || iIcon == 8 || iIcon == 9 )
                {
                    /* Circular DualShock 4 face / stick button */
                    dBg = sqrtf(px * px + py * py) - 27.5f;
                }
                else
                {
                    /* Rounded pill for L1/R1/L2/R2/Options/Touchpad */
                    dBg = fn_fPadDistRoundBox(px, py, 29.0f, 20.5f, 8.0f);
                }

                if ( iIcon == 0 ) /* Cross - Blue */
                {
                    float d1 = fn_fPadDistSeg(px, py, -11.5f, -11.5f, 11.5f, 11.5f);
                    float d2 = fn_fPadDistSeg(px, py,  11.5f, -11.5f,-11.5f, 11.5f);
                    dSym = (d1 < d2 ? d1 : d2) - 3.3f;
                    sr = 0.34f; sg = 0.64f; sb = 1.00f;
                    rr = 0.30f; rg = 0.56f; rb = 0.94f;
                }
                else if ( iIcon == 1 ) /* Circle - Red */
                {
                    dSym = fabsf(sqrtf(px * px + py * py) - 12.0f) - 3.2f;
                    sr = 1.00f; sg = 0.36f; sb = 0.36f;
                    rr = 0.92f; rg = 0.32f; rb = 0.32f;
                }
                else if ( iIcon == 2 ) /* Square - Pink */
                {
                    dSym = fabsf(fn_fPadDistRoundBox(px, py, 11.0f, 11.0f, 1.8f)) - 3.0f;
                    sr = 1.00f; sg = 0.50f; sb = 0.78f;
                    rr = 0.92f; rg = 0.44f; rb = 0.72f;
                }
                else if ( iIcon == 3 ) /* Triangle - Green */
                {
                    float ax = 0.0f, ay = -13.0f, bx = 13.0f, by = 9.5f, cx = -13.0f, cy = 9.5f;
                    float d1 = fn_fPadDistSeg(px, py, ax, ay, bx, by);
                    float d2 = fn_fPadDistSeg(px, py, bx, by, cx, cy);
                    float d3 = fn_fPadDistSeg(px, py, cx, cy, ax, ay);
                    float dm = d1 < d2 ? d1 : d2;
                    dSym = (dm < d3 ? dm : d3) - 3.0f;
                    sr = 0.25f; sg = 0.88f; sb = 0.60f;
                    rr = 0.22f; rg = 0.78f; rb = 0.54f;
                }

                bgA = 1.0f - fn_fPadSmooth(-0.8f, 0.8f, dBg);
                rimA = 1.0f - fn_fPadSmooth(-0.6f, 0.8f, fabsf(dBg + 1.5f) - 1.4f);
                symA = (iIcon <= 3) ? (1.0f - fn_fPadSmooth(-0.7f, 0.7f, dSym)) : 0.0f;

                if ( bgA > 0.0f )
                    fn_vPadBlendPx(a_ucBuf, x, y, 0.08f, 0.09f, 0.13f, bgA * 0.94f);
                if ( rimA > 0.0f )
                    fn_vPadBlendPx(a_ucBuf, x, y, rr, rg, rb, rimA * 0.92f);
                if ( symA > 0.0f )
                    fn_vPadBlendPx(a_ucBuf, x, y, sr, sg, sb, symA);
            }
        }

        if ( iIcon == 4 )      fn_vDrawPadLabel(a_ucBuf, "L1", 3);
        else if ( iIcon == 5 ) fn_vDrawPadLabel(a_ucBuf, "R1", 3);
        else if ( iIcon == 6 ) fn_vDrawPadLabel(a_ucBuf, "L2", 3);
        else if ( iIcon == 7 ) fn_vDrawPadLabel(a_ucBuf, "R2", 3);
        else if ( iIcon == 8 ) fn_vDrawPadLabel(a_ucBuf, "L3", 3);
        else if ( iIcon == 9 ) fn_vDrawPadLabel(a_ucBuf, "R3", 3);
        else if ( iIcon == 10 ) fn_vDrawPadLabel(a_ucBuf, "OPT", 3);
        else if ( iIcon == 11 ) fn_vDrawPadLabel(a_ucBuf, "PAD", 3);

        M_GL(BindTexture)(GL_TEXTURE_2D, gs_a_uiPadIconTex[iIcon]);
        M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        M_GL(TexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        M_GL(TexImage2D)(GL_TEXTURE_2D, 0, GL_RGBA, C_lPadIconSize, C_lPadIconSize,
                         0, GL_RGBA, GL_UNSIGNED_BYTE, a_ucBuf);
    }
    gs_bPadIconsReady = 1;
}

void PS4_fn_vDrawPadIconPx(float fLeft, float fTop, float fRight, float fBottom,
                           int iIconCode, unsigned char ucAlpha)
{
    GLI_tdstTLVertex a_stQuad[6];
    DWORD ulColor = ((DWORD)ucAlpha << 24) | 0x00FFFFFFUL;
    int iIcon = fn_iPadIconIndex(iIconCode);
    int i;

    if ( iIcon < 0 || gs_uiProgram == 0 )
        return;

    GLI_fn_vFlushDraws(0);
    fn_vBuildPadIconTextures();

    for ( i = 0; i < 6; i++ )
    {
        a_stQuad[i].sz = 0.0f;
        a_stQuad[i].rhw = 1.0f;
        a_stQuad[i].color = ulColor;
        a_stQuad[i].specular = 0;
    }
    a_stQuad[0].sx = fLeft;  a_stQuad[0].sy = fTop;    a_stQuad[0].tu = 0.0f; a_stQuad[0].tv = 0.0f;
    a_stQuad[1].sx = fRight; a_stQuad[1].sy = fTop;    a_stQuad[1].tu = 1.0f; a_stQuad[1].tv = 0.0f;
    a_stQuad[2].sx = fRight; a_stQuad[2].sy = fBottom; a_stQuad[2].tu = 1.0f; a_stQuad[2].tv = 1.0f;
    a_stQuad[3] = a_stQuad[0];
    a_stQuad[4] = a_stQuad[2];
    a_stQuad[5].sx = fLeft;  a_stQuad[5].sy = fBottom; a_stQuad[5].tu = 0.0f; a_stQuad[5].tv = 1.0f;

    M_GL(ActiveTexture)(GL_TEXTURE0);
    M_GL(BindTexture)(GL_TEXTURE_2D, gs_a_uiPadIconTex[iIcon]);
    M_GL(Disable)(GL_DEPTH_TEST);
    M_GL(Enable)(GL_BLEND);
    M_GL(BlendFunc)(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    M_GL(Disable)(GL_SCISSOR_TEST);
    M_GL(Disable)(GL_CULL_FACE);
    M_GL(DepthMask)(GL_FALSE);
    M_GL(Viewport)(0, 0, (GLsizei)gs_lDrawableWidth, (GLsizei)gs_lDrawableHeight);
    M_GL(Uniform2f)(gs_p_stProgram->iUScreenSize, gs_xScreenWidth, gs_xScreenHeight);
    M_GL(Uniform1i)(gs_p_stProgram->iUTexture, 0);
    M_GL(Uniform1i)(gs_p_stProgram->iUHasTexture, 1);
    M_GL(Uniform1i)(gs_p_stProgram->iUAlphaFormat, 1);
    M_GL(Uniform1i)(gs_p_stProgram->iUColorOp, GLI_D3DTOP_MODULATE);
    M_GL(Uniform1i)(gs_p_stProgram->iUAlphaOp, GLI_D3DTOP_MODULATE);
    M_GL(Uniform1i)(gs_p_stProgram->iUColorKey, 0);
    M_GL(Uniform1i)(gs_p_stProgram->iUAlphaTest, 0);
    M_GL(Uniform1i)(gs_p_stProgram->iUFog, 0);
    M_GL(BindBuffer)(GL_ARRAY_BUFFER, gs_uiVertexBuffer);
    M_GL(BufferData)(GL_ARRAY_BUFFER, sizeof(a_stQuad), a_stQuad, GL_STREAM_DRAW);
    if ( GLI_g_bPS4ES2Mode )
    {
        fn_vBindTLVertexAttribs();
    }
    M_GL(DrawArrays)(GL_TRIANGLES, 0, 6);
    gs_stCache.bValid = 0;
    if ( gs_p_stTexture != NULL )
    {
        gs_p_stTexture->lAddressMode = -1;
    }
}
#endif /* PS4 */
