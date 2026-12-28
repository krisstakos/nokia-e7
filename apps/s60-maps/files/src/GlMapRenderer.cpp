/*
 * GlMapRenderer.cpp
 *
 * e7 branch: see GlMapRenderer.h
 */

#include "Perf.h" // e7
#include "GlMapRenderer.h"
#include <fbs.h>
#include <w32std.h>
#include <hal.h>
#include <e32math.h>

const TInt KTilePx = 256;
const TInt KMaxTextures = 64;		// RGB565: 128 KB each
const TInt KFadeMs = 180;			// tile fade-in
const TInt KShapeBatch = 256;		// capsules per draw call
const TInt KShapeFloats = 5;		// per vertex: x, y, local x, local y, length

static const char KTexVs[] =
	"attribute vec2 aPos;\n"
	"attribute vec2 aUv;\n"
	"uniform vec2 uScale;\n"
	"uniform vec4 uTurn;\n"
	"uniform vec2 uMid;\n"
	"varying vec2 vUv;\n"
	"void main() {\n"
	"  vec2 q = aPos - uMid;\n"
	"  q = vec2(dot(uTurn.xy, q), dot(uTurn.zw, q)) + uMid;\n"
	"  gl_Position = vec4(q.x * uScale.x - 1.0, 1.0 - q.y * uScale.y, 0.0, 1.0);\n"
	"  vUv = aUv;\n"
	"}\n";

static const char KTexFs[] =
	"precision mediump float;\n"
	"varying vec2 vUv;\n"
	"uniform sampler2D uTex;\n"
	"uniform float uAlpha;\n"
	"void main() {\n"
	"  vec4 c = texture2D(uTex, vUv);\n"
	"  gl_FragColor = vec4(c.rgb, c.a * uAlpha);\n"
	"}\n";

// e7: night map from the day tile, per pixel (same recipe as the CPU's
// CTileBitmapManager::ApplyNightFilter): greyish pixels get their
// lightness inverted with the colour kept, coloured ones (and whole
// satellite photos, uImagery = 1) are only dimmed. Switching day <-> night
// is a uniform away: no tile is decoded again. Products only, no division
// (VideoCore III divides inexactly).
static const char KNightFs[] =
	"precision mediump float;\n"
	"varying vec2 vUv;\n"
	"uniform sampler2D uTex;\n"
	"uniform float uAlpha;\n"
	"uniform float uImagery;\n"
	"void main() {\n"
	"  vec4 t = texture2D(uTex, vUv);\n"
	"  vec3 c = t.rgb;\n"
	"  vec3 dim = c * 0.5508 + vec3(0.0, 0.0, 0.0235);\n"
	"  float mx = max(c.r, max(c.g, c.b));\n"
	"  float mn = min(c.r, min(c.g, c.b));\n"
	"  float w = clamp(1.0 - (mx - mn) * 2.6562, 0.0, 1.0) * (1.0 - uImagery);\n"
	"  float luma = dot(c, vec3(0.3008, 0.5859, 0.1133));\n"
	"  float d = 0.9216 - luma * 1.8008;\n"
	"  vec3 inv = c + vec3(d - 0.0235, d - 0.0078, d + 0.0392);\n"
	"  gl_FragColor = vec4(clamp(mix(dim, inv, w), 0.0, 1.0), t.a * uAlpha);\n"
	"}\n";

// Capsule distance field: local x along the segment (0..length), local y
// across it. Distance to the segment -> coverage with a soft edge.
static const char KShapeVs[] =
	"attribute vec2 aPos;\n"
	"attribute vec3 aLocal;\n"
	"uniform vec2 uScale;\n"
	"uniform vec4 uTurn;\n"
	"uniform vec2 uMid;\n"
	"varying vec3 vLocal;\n"
	"void main() {\n"
	"  vec2 q = aPos - uMid;\n"
	"  q = vec2(dot(uTurn.xy, q), dot(uTurn.zw, q)) + uMid;\n"
	"  gl_Position = vec4(q.x * uScale.x - 1.0, 1.0 - q.y * uScale.y, 0.0, 1.0);\n"
	"  vLocal = aLocal;\n"
	"}\n";

// e7: compiled once per shape kind (KShapeDefines) instead of branching
// on uniforms for every pixel
static const char KShapeFs[] =
	"#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
	"precision highp float;\n"
	"#else\n"
	"precision mediump float;\n"
	"#endif\n"
	"varying vec3 vLocal;\n"
	"uniform vec4 uColor;\n"
	"uniform vec4 uColor2;\n"
	"uniform float uHalfW;\n"
	"uniform float uFeather;\n"
	"uniform float uInner;\n"
	"uniform vec2 uBox;\n"
	"void main() {\n"
	"#ifdef BOX\n"
	// signed distance, negative inside: a radius-0 box is opaque inside
	// (unsigned d = 0 there gave alpha 0.5 -> see-through header corners)
	"  vec2 q = abs(vLocal.xy) - uBox;\n"
	"  float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0);\n"
	"#else\n"
	"  float dx = max(max(-vLocal.x, vLocal.x - vLocal.z), 0.0);\n"
	"  float d = length(vec2(dx, vLocal.y));\n"
	"#endif\n"
	"  float a = clamp((uHalfW - d) / uFeather + 0.5, 0.0, 1.0);\n"
	"#ifdef RING\n"
	"  a *= clamp(d - uInner + 0.5, 0.0, 1.0);\n"
	"#endif\n"
	"#ifdef FILLRING\n"
	"  float sa = uColor2.a * clamp(d - uInner + 0.5, 0.0, 1.0);\n"
	"  float oa = sa + uColor.a * (1.0 - sa);\n"
	"  vec3 c = (uColor2.rgb * sa + uColor.rgb * uColor.a * (1.0 - sa)) / max(oa, 0.001);\n"
	"  gl_FragColor = vec4(c, oa * a);\n"
	"#else\n"
	"  gl_FragColor = vec4(uColor.rgb, uColor.a * a);\n"
	"#endif\n"
	"}\n";

static const char* const KShapeDefines[] =
	{ "", "#define RING\n", "#define BOX\n", "#define FILLRING\n" };

static const char KColorVs[] =
	"attribute vec2 aPos;\n"
	"attribute vec4 aColor;\n"
	"uniform vec2 uScale;\n"
	"uniform vec4 uTurn;\n"
	"uniform vec2 uMid;\n"
	"varying vec4 vColor;\n"
	"void main() {\n"
	"  vec2 q = aPos - uMid;\n"
	"  q = vec2(dot(uTurn.xy, q), dot(uTurn.zw, q)) + uMid;\n"
	"  gl_Position = vec4(q.x * uScale.x - 1.0, 1.0 - q.y * uScale.y, 0.0, 1.0);\n"
	"  vColor = aColor;\n"
	"}\n";

static const char KColorFs[] =
	"precision mediump float;\n"
	"varying vec4 vColor;\n"
	"void main() {\n"
	"  gl_FragColor = vColor;\n"
	"}\n";

static TUint32 TickMs()
	{
	static TInt period = 0; // microseconds per tick
	if (!period)
		HAL::Get(HAL::ENanoTickPeriod, period);
	if (period <= 0)
		period = 1000;
	return (TUint32) ((TUint64) User::NTickCount() * period / 1000);
	}

CGlMapRenderer* CGlMapRenderer::NewL(RWindow* aWindow, const TSize& aSize)
	{
	CGlMapRenderer* self = new (ELeave) CGlMapRenderer();
	CleanupStack::PushL(self);
	self->ConstructL(aWindow, aSize);
	CleanupStack::Pop(self);
	return self;
	}

CGlMapRenderer::CGlMapRenderer() :
		iDisplay(EGL_NO_DISPLAY),
		iSurface(EGL_NO_SURFACE),
		iContext(EGL_NO_CONTEXT),
		iBoxX(-1), iBoxY(-1)
	{
	iTurn[0] = iTurn[3] = 1; // no turn
	iTurn[1] = iTurn[2] = 0;
	}

void CGlMapRenderer::ConstructL(RWindow* aWindow, const TSize& aSize)
	{
	iConvBuf = (TUint16*) User::AllocL(KTilePx * KTilePx * sizeof(TUint16));
	iTriCapacity = 512;
	iTriBuf = (GLfloat*) User::AllocL(iTriCapacity * 6 * sizeof(GLfloat));
	iShapeBuf = (GLfloat*) User::AllocL(KShapeBatch * 6 * KShapeFloats * sizeof(GLfloat));
	iWindow = aWindow;

	iDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if (iDisplay == EGL_NO_DISPLAY || !eglInitialize(iDisplay, NULL, NULL))
		User::Leave(KErrNotSupported);
	eglBindAPI(EGL_OPENGL_ES_API);

	EGLint configAttribs[] =
		{
		EGL_SURFACE_TYPE, iWindow ? EGL_WINDOW_BIT : EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_BUFFER_SIZE, 32,
		EGL_NONE
		};
	EGLint count = 0;
	if (!eglChooseConfig(iDisplay, configAttribs, &iConfig, 1, &count) || count < 1)
		User::Leave(KErrNotSupported);

	const EGLint contextAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	iContext = eglCreateContext(iDisplay, iConfig, EGL_NO_CONTEXT, contextAttribs);
	if (iContext == EGL_NO_CONTEXT)
		User::Leave(KErrNotSupported);

	CreateSurfaceL(aSize);

	iTexProgram = LinkL(KTexVs, KTexFs);
	iTexPos = glGetAttribLocation(iTexProgram, "aPos");
	iTexUv = glGetAttribLocation(iTexProgram, "aUv");
	iTexScale = glGetUniformLocation(iTexProgram, "uScale");
	iTexSampler = glGetUniformLocation(iTexProgram, "uTex");
	iTexAlpha = glGetUniformLocation(iTexProgram, "uAlpha");
	AddTurnUniforms(iTexProgram);

	iNightProgram = LinkL(KTexVs, KNightFs);
	iNightPos = glGetAttribLocation(iNightProgram, "aPos");
	iNightUv = glGetAttribLocation(iNightProgram, "aUv");
	iNightScale = glGetUniformLocation(iNightProgram, "uScale");
	iNightSampler = glGetUniformLocation(iNightProgram, "uTex");
	iNightAlpha = glGetUniformLocation(iNightProgram, "uAlpha");
	iNightImagery = glGetUniformLocation(iNightProgram, "uImagery");
	AddTurnUniforms(iNightProgram);

	for (TInt k = 0; k < EShapeKinds; k++)
		{
		// "#define" lines go first (the precision statement follows them)
		const TInt dl = User::StringLength((const TUint8*) KShapeDefines[k]);
		const TInt sl = sizeof(KShapeFs);
		char* fs = (char*) User::AllocLC(dl + sl);
		Mem::Copy(fs, KShapeDefines[k], dl);
		Mem::Copy(fs + dl, KShapeFs, sl);
		TShapeProgram& p = iShape[k];
		p.iProgram = LinkL(KShapeVs, fs);
		CleanupStack::PopAndDestroy(fs);
		p.iPos = glGetAttribLocation(p.iProgram, "aPos");
		p.iLocal = glGetAttribLocation(p.iProgram, "aLocal");
		p.iScale = glGetUniformLocation(p.iProgram, "uScale");
		p.iColor = glGetUniformLocation(p.iProgram, "uColor");
		p.iColor2 = glGetUniformLocation(p.iProgram, "uColor2");
		p.iHalfW = glGetUniformLocation(p.iProgram, "uHalfW");
		p.iFeather = glGetUniformLocation(p.iProgram, "uFeather");
		p.iInner = glGetUniformLocation(p.iProgram, "uInner");
		p.iBox = glGetUniformLocation(p.iProgram, "uBox");
		AddTurnUniforms(p.iProgram);
		}

	iColorProgram = LinkL(KColorVs, KColorFs);
	iColorPos = glGetAttribLocation(iColorProgram, "aPos");
	iColorColor = glGetAttribLocation(iColorProgram, "aColor");
	iColorScale = glGetUniformLocation(iColorProgram, "uScale");
	AddTurnUniforms(iColorProgram);
	}

// e7: the whole frame turned and scaled about the screen centre (the
// portrait <-> landscape animation); identity otherwise
void CGlMapRenderer::AddTurnUniforms(GLuint aProgram)
	{
	if (iTurnLocs >= KMaxTurnLocs)
		return;
	TTurnLoc& l = iTurnLoc[iTurnLocs++];
	l.iProgram = aProgram;
	l.iTurn = glGetUniformLocation(aProgram, "uTurn");
	l.iMid = glGetUniformLocation(aProgram, "uMid");
	}

void CGlMapRenderer::SetTurn(TReal aDegrees, TReal aScale)
	{
	TReal c = 1, s = 0;
	if (aDegrees != 0)
		{
		Math::Cos(c, aDegrees * KPi / 180);
		Math::Sin(s, aDegrees * KPi / 180);
		}
	// screen y points down: positive degrees turn clockwise
	iTurn[0] = (GLfloat) (c * aScale); iTurn[1] = (GLfloat) (-s * aScale);
	iTurn[2] = (GLfloat) (s * aScale); iTurn[3] = (GLfloat) (c * aScale);
	}

CGlMapRenderer::~CGlMapRenderer()
	{
	if (iDisplay != EGL_NO_DISPLAY)
		{
		if (iSurface != EGL_NO_SURFACE)
			eglMakeCurrent(iDisplay, iSurface, iSurface, iContext);
		for (TInt i = 0; i < iTextures.Count(); i++)
			glDeleteTextures(1, &iTextures[i].iId);
		for (TInt s = 0; s < 2; s++)
			if (iOverlay[s])
				glDeleteTextures(1, &iOverlay[s]);
		if (iTexProgram)
			glDeleteProgram(iTexProgram);
		if (iNightProgram)
			glDeleteProgram(iNightProgram);
		for (TInt k = 0; k < EShapeKinds; k++)
			if (iShape[k].iProgram)
				glDeleteProgram(iShape[k].iProgram);
		if (iColorProgram)
			glDeleteProgram(iColorProgram);
		DestroySurface();
		if (iContext != EGL_NO_CONTEXT)
			eglDestroyContext(iDisplay, iContext);
		eglTerminate(iDisplay);
		}
	iTextures.Close();
	delete iTarget;
	User::Free(iConvBuf);
	User::Free(iShapeBuf);
	User::Free(iTriBuf);
	}

void CGlMapRenderer::CreateSurfaceL(const TSize& aSize)
	{
	if (iWindow)
		iSurface = eglCreateWindowSurface(iDisplay, iConfig, (EGLNativeWindowType) iWindow, NULL);
	else
		{
		const EGLint attribs[] = { EGL_WIDTH, aSize.iWidth, EGL_HEIGHT, aSize.iHeight, EGL_NONE };
		iSurface = eglCreatePbufferSurface(iDisplay, iConfig, attribs);
		}
	if (iSurface == EGL_NO_SURFACE)
		User::Leave(KErrNotSupported);
	if (!eglMakeCurrent(iDisplay, iSurface, iSurface, iContext))
		User::Leave(KErrNotSupported);

	if (!iWindow)
		{
		delete iTarget;
		iTarget = NULL;
		iTarget = new (ELeave) CFbsBitmap();
		User::LeaveIfError(iTarget->Create(aSize, EColor16MU));
		}
	iSize = aSize;
	}

void CGlMapRenderer::DestroySurface()
	{
	if (iSurface != EGL_NO_SURFACE)
		{
		eglMakeCurrent(iDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		eglDestroySurface(iDisplay, iSurface);
		iSurface = EGL_NO_SURFACE;
		}
	}

GLuint CGlMapRenderer::CompileL(GLenum aType, const char* aSource)
	{
	GLuint shader = glCreateShader(aType);
	glShaderSource(shader, 1, &aSource, NULL);
	glCompileShader(shader);
	GLint ok = 0;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok)
		{
		glDeleteShader(shader);
		User::Leave(KErrNotSupported);
		}
	return shader;
	}

GLuint CGlMapRenderer::LinkL(const char* aVs, const char* aFs)
	{
	GLuint vs = CompileL(GL_VERTEX_SHADER, aVs);
	GLuint fs = CompileL(GL_FRAGMENT_SHADER, aFs);
	GLuint program = glCreateProgram();
	glAttachShader(program, vs);
	glAttachShader(program, fs);
	glLinkProgram(program);
	glDeleteShader(vs);
	glDeleteShader(fs);
	GLint linked = 0;
	glGetProgramiv(program, GL_LINK_STATUS, &linked);
	if (!linked)
		{
		glDeleteProgram(program);
		User::Leave(KErrNotSupported);
		}
	return program;
	}

void CGlMapRenderer::BeginFrameL(const TSize& aSize, const TRgb& aBackground)
	{
	if (aSize != iSize)
		{ // screen rotated: new surface (textures survive with the context)
		DestroySurface();
		CreateSurfaceL(aSize);
		}
	else if (!eglMakeCurrent(iDisplay, iSurface, iSurface, iContext))
		User::Leave(KErrGeneral);

	iFrame++;
	iFrameTick = TickMs();
	iFading = EFalse;
	iUploads = 0;
	glViewport(0, 0, iSize.iWidth, iSize.iHeight);
	glClearColor(aBackground.Red() / 255.0f, aBackground.Green() / 255.0f, aBackground.Blue() / 255.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	iBlend = ETrue;
	SetBlend(EFalse);
	iCurrentProgram = 0;
	glActiveTexture(GL_TEXTURE0);
	}

void CGlMapRenderer::EndFrameL()
	{
	if (iWindow)
		{
		const TUint32 t0 = Perf::NowUs();
		const EGLBoolean ok = eglSwapBuffers(iDisplay, iSurface);
		Perf::Swap(Perf::Since(t0));
		if (!ok)
			User::Leave(KErrGeneral);
		return;
		}
	glFinish();
	if (!eglCopyBuffers(iDisplay, iSurface, (EGLNativePixmapType) iTarget))
		User::Leave(KErrGeneral);
	}

void CGlMapRenderer::SetBlend(TBool aOn)
	{
	if (aOn == iBlend)
		return;
	iBlend = aOn;
	if (aOn)
		glEnable(GL_BLEND);
	else
		glDisable(GL_BLEND);
	}

void CGlMapRenderer::UseProgram(GLuint aProgram)
	{
	if (aProgram == iCurrentProgram)
		return;
	iCurrentProgram = aProgram;
	glUseProgram(aProgram);
	const GLfloat sx = 2.0f / iSize.iWidth, sy = 2.0f / iSize.iHeight;
	for (TInt i = 0; i < iTurnLocs; i++)
		if (iTurnLoc[i].iProgram == aProgram)
			{
			glUniform4f(iTurnLoc[i].iTurn, iTurn[0], iTurn[1], iTurn[2], iTurn[3]);
			glUniform2f(iTurnLoc[i].iMid, iSize.iWidth * 0.5f, iSize.iHeight * 0.5f);
			}
	if (aProgram == iTexProgram)
		{
		glUniform2f(iTexScale, sx, sy);
		glUniform1i(iTexSampler, 0);
		}
	else if (aProgram == iNightProgram)
		{
		glUniform2f(iNightScale, sx, sy);
		glUniform1i(iNightSampler, 0);
		glUniform1f(iNightImagery, iNightImageryValue);
		}
	else if (aProgram == iColorProgram)
		glUniform2f(iColorScale, sx, sy);
	else
		{
		for (TInt k = 0; k < EShapeKinds; k++)
			if (aProgram == iShape[k].iProgram)
				glUniform2f(iShape[k].iScale, sx, sy);
		}
	}

// ---------------------------------------------------------------------------
// Tiles
// ---------------------------------------------------------------------------

TInt CGlMapRenderer::FindTexture(const TTile& aTile) const
	{
	for (TInt i = 0; i < iTextures.Count(); i++)
		{
		const TTile& t = iTextures[i].iTile;
		if (t.iX == aTile.iX && t.iY == aTile.iY && t.iZ == aTile.iZ)
			return i;
		}
	return KErrNotFound;
	}

TBool CGlMapRenderer::HasTile(const TTile& aTile) const
	{
	return FindTexture(aTile) >= 0;
	}

TReal CGlMapRenderer::PrepareTileL(const TTile& aTile, const CFbsBitmap* aBitmap)
	{
	const TInt found = FindTexture(aTile);
	if (found >= 0 && iTextures[found].iBitmap == aBitmap)
		{
		TTexture& t = iTextures[found];
		t.iLastUsed = iFrame;
		const TUint32 age = iFrameTick - t.iShownAt;
		if (age >= (TUint32) KFadeMs)
			return 1.0;
		iFading = ETrue;
		return (TReal) age / KFadeMs;
		}

	// Convert to RGB565 (half the memory of RGBA; tiles have no alpha)
	TSize size = aBitmap->SizeInPixels();
	if (size.iWidth != KTilePx || size.iHeight != KTilePx)
		User::Leave(KErrNotSupported);
	// e7: a few uploads per frame; the parent tile covers the gap meanwhile
	const TInt KMaxUploadsPerFrame = 2;
	if (iUploads >= KMaxUploadsPerFrame)
		{
		iFading = ETrue; // one more frame please
		return -1.0;
		}
	iUploads++;
	const TUint32 perfT0 = Perf::NowUs();
	ConvertTile(aBitmap);

	TInt idx = found;
	if (idx < 0 && iTextures.Count() >= KMaxTextures)
		{ // evict the least recently drawn
		for (TInt i = 0; i < iTextures.Count(); i++)
			if (idx < 0 || iTextures[i].iLastUsed < iTextures[idx].iLastUsed)
				idx = i;
		}
	const TBool isNew = (found < 0);
	TBool allocated = ETrue; // a reused texture keeps its 256 x 256 storage
	if (idx < 0)
		{
		TTexture t;
		glGenTextures(1, &t.iId);
		iTextures.AppendL(t);
		idx = iTextures.Count() - 1;
		allocated = EFalse;
		}
	TTexture& t = iTextures[idx];
	t.iTile = aTile;
	t.iBitmap = aBitmap;
	t.iLastUsed = iFrame;
	if (isNew) // a reloaded bitmap of a tile already on screen does not fade again
		t.iShownAt = iFrameTick;

	glBindTexture(GL_TEXTURE_2D, t.iId);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
	if (allocated)
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, KTilePx, KTilePx, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, iConvBuf);
	else
		{
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, KTilePx, KTilePx, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, iConvBuf);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		}
	Perf::Upload(Perf::Since(perfT0));
	if (!isNew)
		return 1.0;
	iFading = ETrue;
	return 0.0;
	}

// Bitmap -> RGB565 in iConvBuf, straight from the bitmap's memory
void CGlMapRenderer::ConvertTile(const CFbsBitmap* aBitmap)
	{
	const TDisplayMode mode = aBitmap->DisplayMode();
	const TInt bpp = mode == EColor16M ? 3 : ((mode == EColor16MU || mode == EColor16MA) ? 4 : 0);
	if (!bpp)
		{ // unexpected mode: let the server convert
		TBuf8<KTilePx * 4> line;
		for (TInt y = 0; y < KTilePx; y++)
			{
			aBitmap->GetScanLine(line, TPoint(0, y), KTilePx, EColor16MU);
			const TUint32* src = (const TUint32*) line.Ptr();
			TUint16* dst = iConvBuf + y * KTilePx;
			for (TInt x = 0; x < KTilePx; x++)
				{
				const TUint32 p = src[x]; // 0x00RRGGBB
				dst[x] = (TUint16) (((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F));
				}
			}
		return;
		}
	const TInt stride = CFbsBitmap::ScanLineLength(KTilePx, mode);
	aBitmap->BeginDataAccess();
	const TUint8* base = (const TUint8*) aBitmap->DataAddress();
	for (TInt y = 0; y < KTilePx; y++)
		{
		const TUint8* p = base + y * stride; // memory order: B, G, R (, X)
		TUint16* dst = iConvBuf + y * KTilePx;
		for (TInt x = 0; x < KTilePx; x++, p += bpp)
			dst[x] = (TUint16) (((p[2] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[0] >> 3));
		}
	aBitmap->EndDataAccess(ETrue);
	}

void CGlMapRenderer::DrawTile(const TTile& aTile, const TReal aCorners[8],
		TReal aU0, TReal aV0, TReal aU1, TReal aV1, TReal aAlpha)
	{
	const TInt idx = FindTexture(aTile);
	if (idx < 0 || aAlpha <= 0)
		return;
	iTextures[idx].iLastUsed = iFrame;
	const GLint posAttr = iNightTiles ? iNightPos : iTexPos;
	const GLint uvAttr = iNightTiles ? iNightUv : iTexUv;
	UseProgram(iNightTiles ? iNightProgram : iTexProgram);
	SetBlend(aAlpha < 1.0);
	glUniform1f(iNightTiles ? iNightAlpha : iTexAlpha, (GLfloat) aAlpha);
	glBindTexture(GL_TEXTURE_2D, iTextures[idx].iId);

	// strip order: top left, bottom left, top right, bottom right
	const GLfloat pos[8] =
		{
		(GLfloat) aCorners[0], (GLfloat) aCorners[1],
		(GLfloat) aCorners[6], (GLfloat) aCorners[7],
		(GLfloat) aCorners[2], (GLfloat) aCorners[3],
		(GLfloat) aCorners[4], (GLfloat) aCorners[5]
		};
	const GLfloat uv[8] =
		{
		(GLfloat) aU0, (GLfloat) aV0,
		(GLfloat) aU0, (GLfloat) aV1,
		(GLfloat) aU1, (GLfloat) aV0,
		(GLfloat) aU1, (GLfloat) aV1
		};
	glEnableVertexAttribArray(posAttr);
	glEnableVertexAttribArray(uvAttr);
	glVertexAttribPointer(posAttr, 2, GL_FLOAT, GL_FALSE, 0, pos);
	glVertexAttribPointer(uvAttr, 2, GL_FLOAT, GL_FALSE, 0, uv);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisableVertexAttribArray(posAttr);
	glDisableVertexAttribArray(uvAttr);
	}

void CGlMapRenderer::SetNightTiles(TBool aNight, TBool aImagery)
	{
	iNightTiles = aNight;
	const GLfloat v = aImagery ? 1.0f : 0.0f;
	if (v != iNightImageryValue)
		{
		iNightImageryValue = v;
		if (iCurrentProgram == iNightProgram)
			glUniform1f(iNightImagery, v);
		}
	}

// ---------------------------------------------------------------------------
// Vector shapes
// ---------------------------------------------------------------------------

void CGlMapRenderer::FlushShapes(const TRgb& aColor, TReal aHalfWidth, TReal aFeather, TReal aInner)
	{
	if (!iShapeVerts)
		return;
	const TShapeProgram& p = iShape[iFillRing ? EShapeFillRing
			: (iBoxX >= 0 ? EShapeBox : (aInner >= 0 ? EShapeRing : EShapeCapsule))];
	UseProgram(p.iProgram);
	SetBlend(ETrue);
	glUniform4f(p.iColor, aColor.Red() / 255.0f, aColor.Green() / 255.0f,
			aColor.Blue() / 255.0f, aColor.Alpha() / 255.0f);
	if (iFillRing)
		glUniform4f(p.iColor2, iShapeColor2.Red() / 255.0f, iShapeColor2.Green() / 255.0f,
				iShapeColor2.Blue() / 255.0f, iShapeColor2.Alpha() / 255.0f);
	glUniform1f(p.iHalfW, (GLfloat) aHalfWidth);
	glUniform1f(p.iFeather, (GLfloat) (aFeather > 0.1 ? aFeather : 0.1));
	if (p.iInner >= 0)
		glUniform1f(p.iInner, (GLfloat) aInner);
	if (p.iBox >= 0)
		glUniform2f(p.iBox, (GLfloat) iBoxX, (GLfloat) iBoxY);
	const GLsizei stride = KShapeFloats * sizeof(GLfloat);
	glEnableVertexAttribArray(p.iPos);
	glEnableVertexAttribArray(p.iLocal);
	glVertexAttribPointer(p.iPos, 2, GL_FLOAT, GL_FALSE, stride, iShapeBuf);
	glVertexAttribPointer(p.iLocal, 3, GL_FLOAT, GL_FALSE, stride, iShapeBuf + 2);
	glDrawArrays(GL_TRIANGLES, 0, iShapeVerts);
	glDisableVertexAttribArray(p.iPos);
	glDisableVertexAttribArray(p.iLocal);
	iShapeVerts = 0;
	}

void CGlMapRenderer::AddCapsule(TReal aX0, TReal aY0, TReal aX1, TReal aY1, TReal aR,
		const TRgb& aColor, TReal aHalfWidth, TReal aFeather, TReal aInner)
	{
	if (iShapeVerts + 6 > KShapeBatch * 6)
		FlushShapes(aColor, aHalfWidth, aFeather, aInner);
	TReal dx = aX1 - aX0, dy = aY1 - aY0;
	TReal len;
	Math::Sqrt(len, dx * dx + dy * dy);
	if (len < 0.001)
		{
		dx = 1;
		dy = 0;
		len = 0;
		}
	else
		{
		dx /= len;
		dy /= len;
		}
	const TReal nx = -dy, ny = dx;
	// corners: local (-r, r), (-r, -r), (len + r, r), (len + r, -r)
	const TReal px[4] = { aX0 - dx * aR + nx * aR, aX0 - dx * aR - nx * aR, aX1 + dx * aR + nx * aR, aX1 + dx * aR - nx * aR };
	const TReal py[4] = { aY0 - dy * aR + ny * aR, aY0 - dy * aR - ny * aR, aY1 + dy * aR + ny * aR, aY1 + dy * aR - ny * aR };
	const TReal lx[4] = { -aR, -aR, len + aR, len + aR };
	const TReal ly[4] = { aR, -aR, aR, -aR };
	const TInt order[6] = { 0, 1, 2, 2, 1, 3 };
	GLfloat* v = iShapeBuf + iShapeVerts * KShapeFloats;
	for (TInt i = 0; i < 6; i++)
		{
		const TInt k = order[i];
		*v++ = (GLfloat) px[k];
		*v++ = (GLfloat) py[k];
		*v++ = (GLfloat) lx[k];
		*v++ = (GLfloat) ly[k];
		*v++ = (GLfloat) len;
		}
	iShapeVerts += 6;
	}

// Liang-Barsky: clips the segment to the rectangle; EFalse when outside
static TBool ClipSegment(TReal &aX0, TReal &aY0, TReal &aX1, TReal &aY1,
		TReal aMinX, TReal aMinY, TReal aMaxX, TReal aMaxY)
	{
	const TReal dx = aX1 - aX0, dy = aY1 - aY0;
	TReal t0 = 0, t1 = 1;
	const TReal p[4] = { -dx, dx, -dy, dy };
	const TReal q[4] = { aX0 - aMinX, aMaxX - aX0, aY0 - aMinY, aMaxY - aY0 };
	for (TInt i = 0; i < 4; i++)
		{
		if (p[i] == 0)
			{
			if (q[i] < 0)
				return EFalse;
			continue;
			}
		const TReal t = q[i] / p[i];
		if (p[i] < 0)
			{
			if (t > t1)
				return EFalse;
			if (t > t0)
				t0 = t;
			}
		else
			{
			if (t < t0)
				return EFalse;
			if (t < t1)
				t1 = t;
			}
		}
	const TReal x0 = aX0, y0 = aY0;
	aX0 = x0 + t0 * dx;
	aY0 = y0 + t0 * dy;
	aX1 = x0 + t1 * dx;
	aY1 = y0 + t1 * dy;
	return ETrue;
	}

void CGlMapRenderer::DrawPolylineL(const TReal* aXY, TInt aPoints, TReal aHalfWidth, const TRgb& aColor)
	{
	const TReal r = aHalfWidth + 2;
	const TReal minX = -r, minY = -r, maxX = iSize.iWidth + r, maxY = iSize.iHeight + r;
	iShapeVerts = 0;
	for (TInt i = 0; i + 1 < aPoints; i++)
		{
		TReal x0 = aXY[2 * i], y0 = aXY[2 * i + 1], x1 = aXY[2 * i + 2], y1 = aXY[2 * i + 3];
		if (!ClipSegment(x0, y0, x1, y1, minX, minY, maxX, maxY))
			continue;
		AddCapsule(x0, y0, x1, y1, r, aColor, aHalfWidth, 1.0, -1.0);
		}
	FlushShapes(aColor, aHalfWidth, 1.0, -1.0);
	}

void CGlMapRenderer::DrawDiscsL(const TReal* aXY, TInt aCount, TReal aRadius, const TRgb& aColor,
		TReal aFeather, TReal aInner)
	{
	const TReal r = aRadius + aFeather + 1;
	iShapeVerts = 0;
	for (TInt i = 0; i < aCount; i++)
		{
		const TReal x = aXY[2 * i], y = aXY[2 * i + 1];
		if (x < -r || y < -r || x > iSize.iWidth + r || y > iSize.iHeight + r)
			continue;
		AddCapsule(x, y, x, y, r, aColor, aRadius, aFeather, aInner);
		}
	FlushShapes(aColor, aRadius, aFeather, aInner);
	}

void CGlMapRenderer::DrawFilledRingL(TReal aX, TReal aY, TReal aRadius, const TRgb& aFill,
		const TRgb& aStroke, TReal aStrokeInner)
	{
	const TReal r = aRadius + 2;
	if (aX < -r || aY < -r || aX > iSize.iWidth + r || aY > iSize.iHeight + r)
		return;
	iShapeVerts = 0;
	iShapeColor2 = aStroke;
	iFillRing = ETrue;
	AddCapsule(aX, aY, aX, aY, r, aFill, aRadius, 1.0, aStrokeInner);
	FlushShapes(aFill, aRadius, 1.0, aStrokeInner);
	iFillRing = EFalse;
	}

void CGlMapRenderer::DrawRoundRectL(TReal aX0, TReal aY0, TReal aX1, TReal aY1,
		TReal aRadius, const TRgb& aColor, TReal aFeather)
	{
	const TReal cx = (aX0 + aX1) / 2, cy = (aY0 + aY1) / 2;
	const TReal hw = (aX1 - aX0) / 2, hh = (aY1 - aY0) / 2;
	TReal r = aRadius;
	if (r > hw) r = hw;
	if (r > hh) r = hh;
	const TReal e = aFeather + 1; // room for the soft edge
	const TReal lx[4] = { -hw - e, hw + e, -hw - e, hw + e };
	const TReal ly[4] = { -hh - e, -hh - e, hh + e, hh + e };
	const TInt order[6] = { 0, 1, 2, 2, 1, 3 };
	GLfloat* v = iShapeBuf;
	for (TInt i = 0; i < 6; i++)
		{
		const TInt k = order[i];
		*v++ = (GLfloat) (cx + lx[k]);
		*v++ = (GLfloat) (cy + ly[k]);
		*v++ = (GLfloat) lx[k];
		*v++ = (GLfloat) ly[k];
		*v++ = 0;
		}
	iShapeVerts = 6;
	iBoxX = hw - r;
	iBoxY = hh - r;
	FlushShapes(aColor, r, aFeather, -1.0);
	iBoxX = iBoxY = -1;
	}

void CGlMapRenderer::DrawTrianglesL(const TReal* aXY, const TUint32* aRgba, TInt aVertices)
	{
	if (aVertices < 3)
		return;
	if (aVertices > iTriCapacity)
		{ // e7: grown once, not allocated on every call
		iTriBuf = (GLfloat*) User::ReAllocL(iTriBuf, aVertices * 6 * sizeof(GLfloat));
		iTriCapacity = aVertices;
		}
	GLfloat* buf = iTriBuf;
	GLfloat* v = buf;
	for (TInt i = 0; i < aVertices; i++)
		{
		const TUint32 c = aRgba[i];
		*v++ = (GLfloat) aXY[2 * i];
		*v++ = (GLfloat) aXY[2 * i + 1];
		*v++ = ((c >> 24) & 0xFF) / 255.0f;
		*v++ = ((c >> 16) & 0xFF) / 255.0f;
		*v++ = ((c >> 8) & 0xFF) / 255.0f;
		*v++ = (c & 0xFF) / 255.0f;
		}
	UseProgram(iColorProgram);
	SetBlend(ETrue);
	const GLsizei stride = 6 * sizeof(GLfloat);
	glEnableVertexAttribArray(iColorPos);
	glEnableVertexAttribArray(iColorColor);
	glVertexAttribPointer(iColorPos, 2, GL_FLOAT, GL_FALSE, stride, buf);
	glVertexAttribPointer(iColorColor, 4, GL_FLOAT, GL_FALSE, stride, buf + 2);
	glDrawArrays(GL_TRIANGLES, 0, aVertices);
	glDisableVertexAttribArray(iColorPos);
	glDisableVertexAttribArray(iColorColor);
	}

// ---------------------------------------------------------------------------
// Overlays
// ---------------------------------------------------------------------------

void CGlMapRenderer::SetOverlayL(TInt aSlot, const CFbsBitmap* aBitmap, const TRect& aSrc)
	{
	iOverlaySize[aSlot] = TSize(aSrc.Width(), aSrc.Height());
	iOverlayPart[aSlot][0] = iOverlayPart[aSlot][1] = TRect();
	const TInt w = aSrc.Width(), h = aSrc.Height();
	if (w <= 0 || h <= 0)
		return;
	const TInt stride = CFbsBitmap::ScanLineLength(aBitmap->SizeInPixels().iWidth, EColor16MA);

	// occupied rows per column (alpha != 0)
	TInt* colTop = (TInt*) User::AllocLC(w * 2 * sizeof(TInt));
	TInt* colBottom = colTop + w;
	for (TInt x = 0; x < w; x++)
		{
		colTop[x] = h;
		colBottom[x] = -1;
		}
	aBitmap->BeginDataAccess();
	const TUint8* base = (const TUint8*) aBitmap->DataAddress();
	TInt minX = w, maxX = -1, minY = h, maxY = -1;
	for (TInt y = 0; y < h; y++)
		{
		const TUint32* src = (const TUint32*) (base + (aSrc.iTl.iY + y) * stride) + aSrc.iTl.iX;
		for (TInt x = 0; x < w; x++)
			{
			if (!(src[x] >> 24))
				continue;
			if (colTop[x] > y) colTop[x] = y;
			colBottom[x] = y;
			if (x < minX) minX = x;
			if (x > maxX) maxX = x;
			if (y < minY) minY = y;
			maxY = y;
			}
		}
	if (maxX < 0)
		{ // fully transparent
		aBitmap->EndDataAccess(ETrue);
		CleanupStack::PopAndDestroy(colTop);
		return;
		}

	// split at the widest run of empty columns
	TInt gapL = 0, gapR = 0; // [gapL, gapR)
	for (TInt x = minX; x <= maxX; )
		{
		if (colBottom[x] >= 0)
			{
			x++;
			continue;
			}
		TInt e = x;
		while (e <= maxX && colBottom[e] < 0)
			e++;
		if (e - x > gapR - gapL)
			{
			gapL = x;
			gapR = e;
			}
		x = e;
		}
	const TInt tw = maxX - minX + 1, th = maxY - minY + 1;
	const TInt KMinGap = 32;
	if (gapR - gapL >= KMinGap)
		{
		for (TInt part = 0; part < 2; part++)
			{
			const TInt x0 = part == 0 ? minX : gapR, x1 = part == 0 ? gapL : maxX + 1;
			TInt t = h, b = -1;
			for (TInt x = x0; x < x1; x++)
				if (colBottom[x] >= 0)
					{
					t = Min(t, colTop[x]);
					b = Max(b, colBottom[x]);
					}
			iOverlayPart[aSlot][part] = TRect(x0 - minX, t - minY, x1 - minX, b + 1 - minY);
			}
		}
	else
		iOverlayPart[aSlot][0] = TRect(0, 0, tw, th);
	CleanupStack::PopAndDestroy(colTop);

	// upload the bounding box
	TUint8* rgba = (TUint8*) User::AllocLC(tw * th * 4);
	for (TInt y = 0; y < th; y++)
		{
		const TUint32* src = (const TUint32*) (base + (aSrc.iTl.iY + minY + y) * stride)
				+ aSrc.iTl.iX + minX;
		TUint8* dst = rgba + y * tw * 4;
		for (TInt x = 0; x < tw; x++)
			{
			const TUint32 p = src[x]; // 0xAARRGGBB
			*dst++ = (TUint8) (p >> 16);
			*dst++ = (TUint8) (p >> 8);
			*dst++ = (TUint8) p;
			*dst++ = (TUint8) (p >> 24);
			}
		}
	aBitmap->EndDataAccess(ETrue);

	if (!iOverlay[aSlot])
		glGenTextures(1, &iOverlay[aSlot]);
	glBindTexture(GL_TEXTURE_2D, iOverlay[aSlot]);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	CleanupStack::PopAndDestroy(rgba);
	iOverlayOrigin[aSlot] = TPoint(minX, minY);
	iOverlayTex[aSlot] = TSize(tw, th);
	}

void CGlMapRenderer::DrawOverlay(TInt aSlot, const TPoint& aPos)
	{
	const TSize t = iOverlayTex[aSlot];
	if (!iOverlay[aSlot] || iOverlaySize[aSlot].iWidth <= 0 || t.iWidth <= 0)
		return;
	UseProgram(iTexProgram);
	SetBlend(ETrue);
	glUniform1f(iTexAlpha, 1.0f);
	glBindTexture(GL_TEXTURE_2D, iOverlay[aSlot]);
	glEnableVertexAttribArray(iTexPos);
	glEnableVertexAttribArray(iTexUv);
	for (TInt part = 0; part < 2; part++)
		{
		const TRect& r = iOverlayPart[aSlot][part];
		if (r.IsEmpty())
			continue;
		const GLfloat x0 = (GLfloat) (aPos.iX + iOverlayOrigin[aSlot].iX + r.iTl.iX);
		const GLfloat y0 = (GLfloat) (aPos.iY + iOverlayOrigin[aSlot].iY + r.iTl.iY);
		const GLfloat x1 = x0 + r.Width(), y1 = y0 + r.Height();
		const GLfloat u0 = (GLfloat) r.iTl.iX / t.iWidth, u1 = (GLfloat) r.iBr.iX / t.iWidth;
		const GLfloat v0 = (GLfloat) r.iTl.iY / t.iHeight, v1 = (GLfloat) r.iBr.iY / t.iHeight;
		const GLfloat pos[8] = { x0, y0, x0, y1, x1, y0, x1, y1 };
		const GLfloat uv[8] = { u0, v0, u0, v1, u1, v0, u1, v1 };
		glVertexAttribPointer(iTexPos, 2, GL_FLOAT, GL_FALSE, 0, pos);
		glVertexAttribPointer(iTexUv, 2, GL_FLOAT, GL_FALSE, 0, uv);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		}
	glDisableVertexAttribArray(iTexPos);
	glDisableVertexAttribArray(iTexUv);
	}
