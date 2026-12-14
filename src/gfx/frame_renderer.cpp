#include "frame_renderer.h"

#include <string.h>

#include "vpshader_frame_vpo.h"
#include "fpshader_yuv_fpo.h"

void FrameRenderer::init(gcmContextData *ctx, u32 max_width, u32 max_height)
{
	mCtx = ctx;
	mVp = (rsxVertexProgram *)vpshader_frame_vpo;
	mFp = (rsxFragmentProgram *)fpshader_yuv_fpo;

	u32 size;
	rsxVertexProgramGetUCode(mVp, &mVpUCode, &size);

	void *fpucode;
	rsxFragmentProgramGetUCode(mFp, &fpucode, &size);
	void *fpmem = rsxMemalign(256, size);
	memcpy(fpmem, fpucode, size);
	rsxAddressToOffset(fpmem, &mFpOffset);

	mPosAttr = rsxVertexProgramGetAttrib(mVp, "position");
	mTexAttr = rsxVertexProgramGetAttrib(mVp, "texcoord");
	mUnit[0] = rsxFragmentProgramGetAttrib(mFp, "texY");
	mUnit[1] = rsxFragmentProgramGetAttrib(mFp, "texU");
	mUnit[2] = rsxFragmentProgramGetAttrib(mFp, "texV");

	u32 ysz = max_width * max_height;
	for (int b = 0; b < 2; b++) {
		for (int p = 0; p < 3; p++) {
			u32 sz = p == 0 ? ysz : ysz / 4;
			mPlane[b][p] = (u8 *)rsxMemalign(128, sz);
			memset(mPlane[b][p], p == 0 ? 16 : 128, sz);  // black
			rsxAddressToOffset(mPlane[b][p], &mPlaneOffset[b][p]);
		}
	}

	mVerts = (f32 *)rsxMemalign(128, 4 * 5 * sizeof(f32));
	rsxAddressToOffset(mVerts, &mVertsOffset);
}

void FrameRenderer::upload(const u8 *yuv, u32 width, u32 height)
{
	s32 back = mFront == 0 ? 1 : 0;
	u32 ysz = width * height, csz = ysz / 4;
	memcpy(mPlane[back][0], yuv, ysz);
	memcpy(mPlane[back][1], yuv + ysz, csz);
	memcpy(mPlane[back][2], yuv + ysz + csz, csz);
	__asm__ volatile("sync" ::: "memory");
	mWidth = width;
	mHeight = height;
	mFront = back;
}

static void bind_plane(gcmContextData *ctx, u8 unit, u32 offset, u32 w, u32 h)
{
	gcmTexture tex;
	memset(&tex, 0, sizeof tex);
	tex.format = GCM_TEXTURE_FORMAT_B8 | GCM_TEXTURE_FORMAT_LIN;
	tex.mipmap = 1;
	tex.dimension = GCM_TEXTURE_DIMS_2D;
	tex.cubemap = GCM_FALSE;
	// B8 has one channel: route it to every component (same as the debug font).
	tex.remap = GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_B_SHIFT |
	            GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_G_SHIFT |
	            GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_R_SHIFT |
	            GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_A_SHIFT |
	            GCM_TEXTURE_REMAP_COLOR_B << GCM_TEXTURE_REMAP_COLOR_B_SHIFT |
	            GCM_TEXTURE_REMAP_COLOR_B << GCM_TEXTURE_REMAP_COLOR_G_SHIFT |
	            GCM_TEXTURE_REMAP_COLOR_B << GCM_TEXTURE_REMAP_COLOR_R_SHIFT |
	            GCM_TEXTURE_REMAP_COLOR_B << GCM_TEXTURE_REMAP_COLOR_A_SHIFT;
	tex.width = w;
	tex.height = h;
	tex.depth = 1;
	tex.pitch = w;
	tex.location = GCM_LOCATION_RSX;
	tex.offset = offset;
	rsxLoadTexture(ctx, unit, &tex);
	rsxTextureControl(ctx, unit, GCM_TRUE, 0, 12 << 8, GCM_TEXTURE_MAX_ANISO_1);
	rsxTextureFilter(ctx, unit, 0, GCM_TEXTURE_LINEAR, GCM_TEXTURE_LINEAR,
	                 GCM_TEXTURE_CONVOLUTION_QUINCUNX);
	rsxTextureWrapMode(ctx, unit, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE,
	                   GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_UNSIGNED_REMAP_NORMAL,
	                   GCM_TEXTURE_ZFUNC_LESS, 0);
}

void FrameRenderer::draw(u32 screen_w, u32 screen_h, u32 visible_height)
{
	if (mFront < 0)
		return;
	if (visible_height == 0 || visible_height > mHeight)
		visible_height = mHeight;

	// Letterbox: fit the picture inside the screen, keeping square pixels.
	u32 key = (mWidth << 16) ^ visible_height ^ (screen_w << 8) ^ (screen_h << 24) ^ mHeight;
	if (key != mLastKey) {
		f32 sx = 1.0f, sy = 1.0f;
		f32 pic = (f32)mWidth / (f32)visible_height;
		f32 scr = (f32)screen_w / (f32)screen_h;
		if (pic > scr)
			sy = scr / pic;
		else
			sx = pic / scr;
		f32 vmax = (f32)visible_height / (f32)mHeight;
		const f32 v[4][5] = {
			{-sx,  sy, 0.0f, 0.0f, 0.0f},
			{ sx,  sy, 0.0f, 1.0f, 0.0f},
			{-sx, -sy, 0.0f, 0.0f, vmax},
			{ sx, -sy, 0.0f, 1.0f, vmax},
		};
		memcpy(mVerts, v, sizeof v);
		mLastKey = key;
	}

	f32 vp_scale[4] = {screen_w * 0.5f, -(f32)screen_h * 0.5f, 0.5f, 0.0f};
	f32 vp_offset[4] = {screen_w * 0.5f, (f32)screen_h * 0.5f, 0.5f, 0.0f};
	rsxSetViewport(mCtx, 0, 0, screen_w, screen_h, 0.0f, 1.0f, vp_scale, vp_offset);

	rsxSetDepthTestEnable(mCtx, GCM_FALSE);
	rsxSetBlendEnable(mCtx, GCM_FALSE);

	rsxLoadVertexProgram(mCtx, mVp, mVpUCode);
	rsxSetVertexAttribOutputMask(mCtx, mVp->output_mask);
	rsxLoadFragmentProgramLocation(mCtx, mFp, mFpOffset, GCM_LOCATION_RSX);

	rsxInvalidateTextureCache(mCtx, GCM_INVALIDATE_TEXTURE);
	bind_plane(mCtx, mUnit[0]->index, mPlaneOffset[mFront][0], mWidth, mHeight);
	bind_plane(mCtx, mUnit[1]->index, mPlaneOffset[mFront][1], mWidth / 2, mHeight / 2);
	bind_plane(mCtx, mUnit[2]->index, mPlaneOffset[mFront][2], mWidth / 2, mHeight / 2);

	rsxBindVertexArrayAttrib(mCtx, mPosAttr->index, 0, mVertsOffset, 5 * sizeof(f32), 3,
	                         GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
	rsxBindVertexArrayAttrib(mCtx, mTexAttr->index, 0, mVertsOffset + 3 * sizeof(f32),
	                         5 * sizeof(f32), 2, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
	rsxDrawVertexArray(mCtx, GCM_TYPE_TRIANGLE_STRIP, 0, 4);
	rsxInvalidateVertexCache(mCtx);

	rsxSetDepthTestEnable(mCtx, GCM_TRUE);
}
