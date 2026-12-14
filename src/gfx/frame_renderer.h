// Shows decoded video frames: planar YUV420 copied into RSX memory as three 8-bit
// textures (double-buffered), converted to RGB in a fragment shader, drawn as a
// fullscreen letterboxed quad.
#pragma once
#include <ppu-types.h>
#include <rsx/rsx.h>

class FrameRenderer {
public:
	void init(gcmContextData *ctx, u32 max_width, u32 max_height);

	// Copies a planar YUV420 picture (Y, then U, then V) into the back buffer and
	// makes it the one draw() shows. Call only after the previous flip completed.
	void upload(const u8 *yuv, u32 width, u32 height);

	// visible_height < height crops coded padding (1080p is coded as 1088 lines).
	void draw(u32 screen_w, u32 screen_h, u32 visible_height);

	bool hasFrame() const { return mFront >= 0; }

private:
	gcmContextData *mCtx = NULL;
	rsxVertexProgram *mVp = NULL;
	rsxFragmentProgram *mFp = NULL;
	void *mVpUCode = NULL;
	u32 mFpOffset = 0;
	rsxProgramAttrib *mPosAttr = NULL;
	rsxProgramAttrib *mTexAttr = NULL;
	rsxProgramAttrib *mUnit[3] = {};

	u8 *mPlane[2][3] = {};
	u32 mPlaneOffset[2][3] = {};
	s32 mFront = -1;
	u32 mWidth = 0, mHeight = 0;

	f32 *mVerts = NULL;  // 4 x (x,y,z, u,v)
	u32 mVertsOffset = 0;
	u32 mLastKey = 0;
};
