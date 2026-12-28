/*
 * GlMapRenderer.h
 *
 * e7 branch: OpenGL ES 2.0 map renderer.
 *  - map tiles as textured quads at any position / scale / rotation, with a
 *    short fade-in and sub-rectangles of cached parent tiles while loading
 *  - anti-aliased vector shapes (route lines, dots, rings) drawn with a
 *    distance field shader, plus vertex coloured triangles for gradients
 *  - RGBA overlay textures (UI chrome that slides without being redrawn)
 *
 * Preferred output is an EGL window surface on the map control's window:
 * the window server composites the control's own (transparent) drawing on
 * top of it, so nothing is copied back to the CPU. When the window surface
 * is not available the frame goes to a pbuffer and is copied into Bitmap()
 * for the control to blit.
 */

#ifndef GLMAPRENDERER_H_
#define GLMAPRENDERER_H_

#include <e32base.h>
#include <gdi.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include "MapMath.h"

class CFbsBitmap;
class RWindow;

class CGlMapRenderer : public CBase
	{
public:
	// aWindow: render straight into this window (NULL: off-screen + copy).
	// Leaves when the device has no usable OpenGL ES 2.0.
	static CGlMapRenderer* NewL(RWindow* aWindow, const TSize& aSize);
	~CGlMapRenderer();
	inline TBool IsWindowSurface() const
		{ return iWindow != NULL; }

	// Frame
	void BeginFrameL(const TSize& aSize, const TRgb& aBackground);
	// Window surface: shows the frame. Pbuffer: the result is in Bitmap().
	void EndFrameL();
	inline CFbsBitmap* Bitmap() const
		{ return iTarget; }

	// Tiles. aCorners: screen positions (sub pixel) of the top left, top
	// right, bottom right and bottom left corners of the drawn area.
	// Uploads the bitmap if needed; returns the fade-in progress 0..1, or
	// -1 when this frame's upload budget is used up (the tile comes in a
	// later frame, IsFading() asks for it; draw the parent meanwhile).
	TReal PrepareTileL(const TTile& aTile, const CFbsBitmap* aBitmap);
	TBool HasTile(const TTile& aTile) const;
	// Draws a part (u, v in 0..1) of a cached tile
	void DrawTile(const TTile& aTile, const TReal aCorners[8],
			TReal aU0, TReal aV0, TReal aU1, TReal aV1, TReal aAlpha);
	// e7: tiles are day bitmaps; at night the shader turns them into the
	// night map (aImagery: satellite photos, only dimmed)
	void SetNightTiles(TBool aNight, TBool aImagery);
	// e7: turn the whole next frame about the screen centre (degrees,
	// clockwise) and scale it; 0, 1 for a normal frame
	void SetTurn(TReal aDegrees, TReal aScale);
	// ETrue when a tile faded in during the last frame (needs another frame)
	inline TBool IsFading() const
		{ return iFading; }

	// Vector shapes (screen pixels). Polyline with round joins and caps.
	void DrawPolylineL(const TReal* aXY, TInt aPoints, TReal aHalfWidth, const TRgb& aColor);
	// Discs; aInner >= 0 draws a ring from aInner to aRadius.
	// aFeather: edge softness in pixels (1 = anti-aliased edge).
	void DrawDiscsL(const TReal* aXY, TInt aCount, TReal aRadius, const TRgb& aColor,
			TReal aFeather = 1.0, TReal aInner = -1.0);
	// Disc filled with aFill and a aStroke ring from aStrokeInner to the
	// edge, in one pass (e.g. the GPS accuracy circle)
	void DrawFilledRingL(TReal aX, TReal aY, TReal aRadius, const TRgb& aFill,
			const TRgb& aStroke, TReal aStrokeInner);
	// Filled rectangle with rounded corners and an anti-aliased (aFeather px) edge
	void DrawRoundRectL(TReal aX0, TReal aY0, TReal aX1, TReal aY1,
			TReal aRadius, const TRgb& aColor, TReal aFeather = 1.0);
	// Triangles with a colour per vertex (aRgba: 0xRRGGBBAA)
	void DrawTrianglesL(const TReal* aXY, const TUint32* aRgba, TInt aVertices);

	// Overlays: aSrc part of an EColor16MA bitmap uploaded into slot 0..1
	void SetOverlayL(TInt aSlot, const CFbsBitmap* aBitmap, const TRect& aSrc);
	void DrawOverlay(TInt aSlot, const TPoint& aPos);
	inline TSize OverlaySize(TInt aSlot) const
		{ return iOverlaySize[aSlot]; }

private:
	CGlMapRenderer();
	void ConstructL(RWindow* aWindow, const TSize& aSize);
	void CreateSurfaceL(const TSize& aSize);
	void DestroySurface();
	GLuint CompileL(GLenum aType, const char* aSource);
	GLuint LinkL(const char* aVs, const char* aFs);
	TInt FindTexture(const TTile& aTile) const;
	void SetBlend(TBool aOn);
	void UseProgram(GLuint aProgram);
	void FlushShapes(const TRgb& aColor, TReal aHalfWidth, TReal aFeather, TReal aInner);
	void ConvertTile(const CFbsBitmap* aBitmap);
	void AddCapsule(TReal aX0, TReal aY0, TReal aX1, TReal aY1, TReal aR,
			const TRgb& aColor, TReal aHalfWidth, TReal aFeather, TReal aInner);

	struct TTexture
		{
		TTile iTile;
		const CFbsBitmap* iBitmap; // the cached bitmap it came from (reloaded -> re-upload)
		GLuint iId;
		TUint iLastUsed;
		TUint32 iShownAt;	// tick count of the upload, for the fade-in
		};
	TInt iUploads;			// tile uploads in this frame
	GLfloat* iTriBuf;		// DrawTrianglesL() vertices, grown as needed
	TInt iTriCapacity;		// in vertices

	RWindow* iWindow;
	EGLDisplay iDisplay;
	EGLConfig iConfig;
	EGLSurface iSurface;
	EGLContext iContext;
	TSize iSize;
	CFbsBitmap* iTarget;	// pbuffer mode only
	// textured quads
	GLuint iTexProgram;
	GLint iTexPos, iTexUv, iTexScale, iTexSampler, iTexAlpha;
	// e7: night tiles
	GLuint iNightProgram;
	GLint iNightPos, iNightUv, iNightScale, iNightSampler, iNightAlpha, iNightImagery;
	TBool iNightTiles;
	GLfloat iNightImageryValue;
	// distance field shapes: one program per kind, no branching per pixel
	enum TShapeKind { EShapeCapsule, EShapeRing, EShapeBox, EShapeFillRing, EShapeKinds };
	struct TShapeProgram
		{
		GLuint iProgram;
		GLint iPos, iLocal, iScale, iColor, iColor2, iHalfW, iFeather, iInner, iBox;
		};
	TShapeProgram iShape[EShapeKinds];
	TRgb iShapeColor2;		// EShapeFillRing: the ring colour
	TBool iFillRing;
	// vertex colours
	GLuint iColorProgram;
	GLint iColorPos, iColorColor, iColorScale;
	GLuint iCurrentProgram;
	// e7: frame turn (SetTurn), per-program uniform handles
	void AddTurnUniforms(GLuint aProgram);
	enum { KMaxTurnLocs = 8 };
	struct TTurnLoc { GLuint iProgram; GLint iTurn, iMid; };
	TTurnLoc iTurnLoc[KMaxTurnLocs];
	TInt iTurnLocs;
	GLfloat iTurn[4];
	TBool iBlend;
	RArray<TTexture> iTextures;
	TUint iFrame;
	TUint32 iFrameTick;
	TBool iFading;
	TUint16* iConvBuf;		// RGB565 upload buffer, one tile
	GLfloat* iShapeBuf;		// shape vertices: x, y, local x, local y, length
	TInt iShapeVerts;
	TReal iBoxX, iBoxY;		// rounded box core half size (< 0: capsules)
	GLuint iOverlay[2];
	TSize iOverlaySize[2];
	// e7: only the non-transparent parts of a band are uploaded and drawn:
	// its bounding box, split in two where a wide empty gap is (left panel
	// and right buttons in landscape)
	TPoint iOverlayOrigin[2];	// of the texture inside the band
	TRect iOverlayPart[2][2];	// in texture pixels; empty: unused
	TSize iOverlayTex[2];
	};

#endif /* GLMAPRENDERER_H_ */
