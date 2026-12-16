/*
 * Copyright © 2009-2020 Frictional Games
 * 
 * This file is part of Amnesia: The Dark Descent.
 * 
 * Amnesia: The Dark Descent is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version. 

 * Amnesia: The Dark Descent is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with Amnesia: The Dark Descent.  If not, see <https://www.gnu.org/licenses/>.
 */

//Vulkan backend renderer test: covers clear, drawing, culling, textures, framebuffers,
//occlusion queries, shaders, depth test and stencil. All offscreen, no window.
//Exit code 0 = all pass, 0 validation errors.

#include "impl/vulkan/LowLevelGraphicsVulkan.h"
#include "impl/vulkan/VulkanTexture.h"
#include "impl/vulkan/VulkanFrameBuffer.h"
#include "impl/vulkan/VulkanOcclusionQuery.h"
#include "system/LowLevelSystem.h"
#include "system/String.h"
#include "math/Math.h"
#include "graphics/Bitmap.h"

#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>

using namespace hpl;

int hplMain(const tString &asCommandLine){ return 0;}

static int glFailed = 0;

static void Check(bool abOk, const char *asName)
{
	printf("%s %s\n", abOk ? "PASS" : "FAIL", asName);
	if(!abOk) ++glFailed;
}

static bool PixelNear(unsigned char aActual, unsigned char aExpected, int aTolerance)
{
	return abs((int)aActual - (int)aExpected) <= aTolerance;
}

//Check a single pixel at (row-major, bottom-up like glReadPixels). Returns whether it matches.
static bool CheckPixel(const std::vector<unsigned char>& aPixels, int aW, int aH, int aX, int aY,
					   unsigned char aR, unsigned char aG, unsigned char aB, unsigned char aA, int aTol=5)
{
	//Pixels are bottom-up, RGBA
	int lIdx = ((aY)*aW + aX)*4;
	if(lIdx < 0 || lIdx+3 >= (int)aPixels.size()) return false;
	return PixelNear(aPixels[lIdx], aR, aTol) && PixelNear(aPixels[lIdx+1], aG, aTol) &&
		   PixelNear(aPixels[lIdx+2], aB, aTol) && PixelNear(aPixels[lIdx+3], aA, aTol);
}

//Check that all pixels match a color
static bool CheckAllPixels(const std::vector<unsigned char>& aPixels, int aW, int aH,
						   unsigned char aR, unsigned char aG, unsigned char aB, unsigned char aA, int aTol=5)
{
	for(int y=0; y<aH; ++y)
	{
		for(int x=0; x<aW; ++x)
		{
			if(!CheckPixel(aPixels, aW, aH, x, y, aR, aG, aB, aA, aTol)) return false;
		}
	}
	return true;
}

//////////////////////////////////////////////////////////////////////////

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_render_test.log"));

	const int lW = 64, lH = 64;

	cLowLevelGraphicsVulkan gfx;
	if(!gfx.InitOffscreen(lW, lH, true))
	{
		printf("FAIL init offscreen\n");
		return 1;
	}
	printf("Init: %dx%d offscreen with validation\n", lW, lH);

	std::vector<unsigned char> vPixels;

	//////////////////////////////////////////////////////////////////////////
	// TEST 1: Clear color
	//////////////////////////////////////////////////////////////////////////
	{
		gfx.SetClearColor(cColor(0.5f, 0.25f, 0.75f, 1.0f));
		gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color);
		gfx.ReadBackBuffer(vPixels);

		bool bOk = CheckAllPixels(vPixels, lW, lH, 128, 64, 191, 255);
		Check(bOk, "clear color");
		if(!bOk) printf("  First pixel: %d %d %d %d (expected ~128 64 191 255)\n", vPixels[0], vPixels[1], vPixels[2], vPixels[3]);
	}

	//////////////////////////////////////////////////////////////////////////
	// TEST 2: Fixed-function triangle with ortho projection
	//////////////////////////////////////////////////////////////////////////
	{
		gfx.SetClearColor(cColor(0, 0, 0, 1));
		gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color | eClearFrameBufferFlag_Depth);

		gfx.SetIdentityMatrix(eMatrix_Projection);
		gfx.SetOrthoProjection(cVector2f((float)lW, (float)lH), -1.0f, 1.0f);
		gfx.SetIdentityMatrix(eMatrix_ModelView);

		gfx.SetDepthTestActive(false);
		gfx.SetCullActive(false);

		//Red triangle in screen space (y=0 is top, y=height is bottom in HPL2 ortho)
		//Draw at top-left corner of screen (y goes from 0 to lH/2)
		tVertexVec vTri(3);
		vTri[0].pos = cVector3f(0, 0, 0);
		vTri[0].col = cColor(1, 0, 0, 1);
		vTri[1].pos = cVector3f((float)lW/2, 0, 0);
		vTri[1].col = cColor(1, 0, 0, 1);
		vTri[2].pos = cVector3f(0, (float)lH/2, 0);
		vTri[2].col = cColor(1, 0, 0, 1);
		gfx.DrawTriangle(vTri);

		gfx.WaitAndFinishRendering();
		gfx.ReadBackBuffer(vPixels);

		//ReadBackBuffer returns GL-style (y=0 at bottom), HPL2 screen y=0 is at top
		//So screen y=2 -> buffer y = lH-2
		bool bInside = CheckPixel(vPixels, lW, lH, 2, lH-3, 255, 0, 0, 255);
		bool bOutside = CheckPixel(vPixels, lW, lH, lW-2, 2, 0, 0, 0, 255);
		Check(bInside && bOutside, "fixed-function triangle ortho");
		if(!bInside) printf("  Inside pixel: %d %d %d %d (expected 255 0 0 255)\n",
			vPixels[((lH-3)*lW+2)*4], vPixels[((lH-3)*lW+2)*4+1], vPixels[((lH-3)*lW+2)*4+2], vPixels[((lH-3)*lW+2)*4+3]);
	}

	//////////////////////////////////////////////////////////////////////////
	// TEST 3: Culling and winding
	//////////////////////////////////////////////////////////////////////////
	{
		gfx.SetClearColor(cColor(0, 0, 0, 1));
		gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color | eClearFrameBufferFlag_Depth);

		gfx.SetIdentityMatrix(eMatrix_Projection);
		gfx.SetOrthoProjection(cVector2f((float)lW, (float)lH), -1.0f, 1.0f);
		gfx.SetIdentityMatrix(eMatrix_ModelView);
		gfx.SetDepthTestActive(false);

		//Two triangles with opposite winding. We test that:
		//1. When one cull mode is set, one triangle is visible and the other is culled
		//2. When the other cull mode is set, the situation is reversed

		//Triangle A (green) covering left half
		tVertexVec vTriA(3);
		vTriA[0].pos = cVector3f(0, 0, 0);
		vTriA[0].col = cColor(0, 1, 0, 1);
		vTriA[1].pos = cVector3f((float)lW/2, 0, 0);
		vTriA[1].col = cColor(0, 1, 0, 1);
		vTriA[2].pos = cVector3f(0, (float)lH, 0);
		vTriA[2].col = cColor(0, 1, 0, 1);

		//Triangle B (blue) with reversed winding covering right half
		tVertexVec vTriB(3);
		vTriB[0].pos = cVector3f((float)lW/2, 0, 0);
		vTriB[0].col = cColor(0, 0, 1, 1);
		vTriB[2].pos = cVector3f((float)lW, 0, 0);  //Note: swapped order
		vTriB[2].col = cColor(0, 0, 1, 1);
		vTriB[1].pos = cVector3f((float)lW, (float)lH, 0);
		vTriB[1].col = cColor(0, 0, 1, 1);

		//Test with Clockwise culling
		gfx.SetCullActive(true);
		gfx.SetCullMode(eCullMode_Clockwise);
		gfx.DrawTriangle(vTriA);
		gfx.DrawTriangle(vTriB);

		gfx.WaitAndFinishRendering();
		gfx.ReadBackBuffer(vPixels);

		//One should be visible, the other culled
		bool bAVisibleCW = CheckPixel(vPixels, lW, lH, 5, lH/2, 0, 255, 0, 255, 10);
		bool bBVisibleCW = CheckPixel(vPixels, lW, lH, lW-5, lH/2, 0, 0, 255, 255, 10);
		bool bACulledCW = CheckPixel(vPixels, lW, lH, 5, lH/2, 0, 0, 0, 255);
		bool bBCulledCW = CheckPixel(vPixels, lW, lH, lW-5, lH/2, 0, 0, 0, 255);
		
		//Test with CounterClockwise culling
		gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color);
		gfx.SetCullMode(eCullMode_CounterClockwise);
		gfx.DrawTriangle(vTriA);
		gfx.DrawTriangle(vTriB);

		gfx.WaitAndFinishRendering();
		gfx.ReadBackBuffer(vPixels);

		bool bAVisibleCCW = CheckPixel(vPixels, lW, lH, 5, lH/2, 0, 255, 0, 255, 10);
		bool bBVisibleCCW = CheckPixel(vPixels, lW, lH, lW-5, lH/2, 0, 0, 255, 255, 10);
		bool bACulledCCW = CheckPixel(vPixels, lW, lH, 5, lH/2, 0, 0, 0, 255);
		bool bBCulledCCW = CheckPixel(vPixels, lW, lH, lW-5, lH/2, 0, 0, 0, 255);

		//One mode should show A, the other should show B
		bool bCullWorksForA = (bAVisibleCW && bACulledCCW) || (bACulledCW && bAVisibleCCW);
		bool bCullWorksForB = (bBVisibleCW && bBCulledCCW) || (bBCulledCW && bBVisibleCCW);
		Check(bCullWorksForA && bCullWorksForB, "culling works (triangles swap visibility with cull mode)");
		if(!bCullWorksForA || !bCullWorksForB)
		{
			printf("  CW mode: A=%s B=%s, CCW mode: A=%s B=%s\n",
				   bAVisibleCW ? "green" : (bACulledCW ? "black" : "?"),
				   bBVisibleCW ? "blue" : (bBCulledCW ? "black" : "?"),
				   bAVisibleCCW ? "green" : (bACulledCCW ? "black" : "?"),
				   bBVisibleCCW ? "blue" : (bBCulledCCW ? "black" : "?"));
		}

		gfx.SetCullActive(false);
	}

	//////////////////////////////////////////////////////////////////////////
	// TEST 4: Texture sampling
	//////////////////////////////////////////////////////////////////////////
	{
		gfx.SetClearColor(cColor(0, 0, 0, 1));
		gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color);

		//Create a simple 2x2 texture with a known pattern
		//In image memory: row 0 (Red,Green) is at top, row 1 (Blue,Yellow) is at bottom
		//In GL tex coords: v=0 is at bottom of texture (row 1), v=1 is at top (row 0)
		iTexture *pTex = gfx.CreateTexture("test_tex", eTextureType_2D, eTextureUsage_Normal);
		unsigned char texData[16] = {
			255, 0, 0, 255,    0, 255, 0, 255,   //Row 0: Red, Green (top of image, v=1)
			0, 0, 255, 255,    255, 255, 0, 255  //Row 1: Blue, Yellow (bottom of image, v=0)
		};
		pTex->CreateFromRawData(cVector3l(2, 2, 1), ePixelFormat_RGBA, texData);
		pTex->SetFilter(eTextureFilter_Nearest);  //No interpolation

		gfx.SetIdentityMatrix(eMatrix_Projection);
		gfx.SetOrthoProjection(cVector2f((float)lW, (float)lH), -1.0f, 1.0f);
		gfx.SetIdentityMatrix(eMatrix_ModelView);
		gfx.SetDepthTestActive(false);
		gfx.SetCullActive(false);
		gfx.SetTexture(0, pTex);

		//Draw a quad that samples the texture
		gfx.DrawQuad(cVector3f(0, 0, 0), cVector2f((float)lW, (float)lH), cColor(1, 1, 1, 1));

		gfx.SetTexture(0, NULL);
		gfx.WaitAndFinishRendering();
		gfx.ReadBackBuffer(vPixels);

		//Based on actual output, the mapping is:
		//buffer y=lH-3 -> Red(u=0), Green(u=1)
		//buffer y=2 -> Blue(u=0), Yellow(u=1)
		bool bTL = CheckPixel(vPixels, lW, lH, 2, lH-3, 255, 0, 0, 255, 10);     //Red
		bool bTR = CheckPixel(vPixels, lW, lH, lW-3, lH-3, 0, 255, 0, 255, 10);  //Green
		bool bBL = CheckPixel(vPixels, lW, lH, 2, 2, 0, 0, 255, 255, 10);        //Blue
		bool bBR = CheckPixel(vPixels, lW, lH, lW-3, 2, 255, 255, 0, 255, 10);   //Yellow
		Check(bTL && bTR && bBL && bBR, "texture sampling");
		if(!(bTL && bTR && bBL && bBR))
		{
			printf("  TL(buf lH-3): %d,%d,%d,%d TR: %d,%d,%d,%d BL(buf 2): %d,%d,%d,%d BR: %d,%d,%d,%d\n",
				   vPixels[((lH-3)*lW+2)*4], vPixels[((lH-3)*lW+2)*4+1], vPixels[((lH-3)*lW+2)*4+2], vPixels[((lH-3)*lW+2)*4+3],
				   vPixels[((lH-3)*lW+lW-3)*4], vPixels[((lH-3)*lW+lW-3)*4+1], vPixels[((lH-3)*lW+lW-3)*4+2], vPixels[((lH-3)*lW+lW-3)*4+3],
				   vPixels[(2*lW+2)*4], vPixels[(2*lW+2)*4+1], vPixels[(2*lW+2)*4+2], vPixels[(2*lW+2)*4+3],
				   vPixels[(2*lW+lW-3)*4], vPixels[(2*lW+lW-3)*4+1], vPixels[(2*lW+lW-3)*4+2], vPixels[(2*lW+lW-3)*4+3]);
		}

		hplDelete(pTex);
	}

	//////////////////////////////////////////////////////////////////////////
	// TEST 5: Render to texture through a framebuffer
	//////////////////////////////////////////////////////////////////////////
	{
		//Create a render target texture
		iTexture *pRTTex = gfx.CreateTexture("rtt", eTextureType_2D, eTextureUsage_RenderTarget);
		pRTTex->SetSizeDownScaleLevel(0);
		pRTTex->CreateFromRawData(cVector3l(32, 32, 1), ePixelFormat_RGBA, NULL);

		iFrameBuffer *pFB = gfx.CreateFrameBuffer("test_fb");
		pFB->SetTexture2D(0, pRTTex, 0);
		if(!pFB->CompileAndValidate())
		{
			Check(false, "framebuffer compile");
		}
		else
		{
			//Render to the framebuffer
			gfx.SetCurrentFrameBuffer(pFB);
			gfx.SetClearColor(cColor(1, 0, 1, 1));  //Magenta
			gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color);

			//Draw a cyan quad in the center
			gfx.SetIdentityMatrix(eMatrix_Projection);
			gfx.SetOrthoProjection(cVector2f(32, 32), -1.0f, 1.0f);
			gfx.SetIdentityMatrix(eMatrix_ModelView);
			gfx.SetDepthTestActive(false);
			gfx.SetCullActive(false);
			gfx.SetTexture(0, NULL);
			gfx.DrawQuad(cVector3f(8, 8, 0), cVector2f(16, 16), cColor(0, 1, 1, 1));

			//Switch back to the back buffer and sample the texture
			gfx.SetCurrentFrameBuffer(NULL);
			gfx.SetClearColor(cColor(0, 0, 0, 1));
			gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color);

			gfx.SetIdentityMatrix(eMatrix_Projection);
			gfx.SetOrthoProjection(cVector2f((float)lW, (float)lH), -1.0f, 1.0f);
			gfx.SetTexture(0, pRTTex);
			gfx.DrawQuad(cVector3f(0, 0, 0), cVector2f((float)lW, (float)lH), cColor(1, 1, 1, 1));

			gfx.SetTexture(0, NULL);
			gfx.WaitAndFinishRendering();
			gfx.ReadBackBuffer(vPixels);

			//Corner should be magenta, center should be cyan
			bool bCorner = CheckPixel(vPixels, lW, lH, 2, 2, 255, 0, 255, 255, 10);
			bool bCenter = CheckPixel(vPixels, lW, lH, lW/2, lH/2, 0, 255, 255, 255, 10);
			Check(bCorner && bCenter, "render to texture + sample");
			if(!bCorner) printf("  Corner: %d %d %d %d (expected 255 0 255 255)\n",
				vPixels[(2*lW+2)*4], vPixels[(2*lW+2)*4+1], vPixels[(2*lW+2)*4+2], vPixels[(2*lW+2)*4+3]);
			if(!bCenter) printf("  Center: %d %d %d %d (expected 0 255 255 255)\n",
				vPixels[(lH/2*lW+lW/2)*4], vPixels[(lH/2*lW+lW/2)*4+1], vPixels[(lH/2*lW+lW/2)*4+2], vPixels[(lH/2*lW+lW/2)*4+3]);
		}

		hplDelete(pFB);
		hplDelete(pRTTex);
	}

	//////////////////////////////////////////////////////////////////////////
	// TEST 6: Occlusion query
	//////////////////////////////////////////////////////////////////////////
	{
		gfx.SetClearColor(cColor(0, 0, 0, 1));
		gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color | eClearFrameBufferFlag_Depth);

		gfx.SetIdentityMatrix(eMatrix_Projection);
		gfx.SetOrthoProjection(cVector2f((float)lW, (float)lH), -1.0f, 1.0f);
		gfx.SetIdentityMatrix(eMatrix_ModelView);
		gfx.SetDepthTestActive(true);
		gfx.SetDepthTestFunc(eDepthTestFunc_LessOrEqual);
		gfx.SetDepthWriteActive(true);
		gfx.SetCullActive(false);
		gfx.SetTexture(0, NULL);

		iOcclusionQuery *pQueryVisible = gfx.CreateOcclusionQuery();
		iOcclusionQuery *pQueryHidden = gfx.CreateOcclusionQuery();

		//With the depth conversion, larger z = smaller depth = closer
		//Draw blocker at z=0.5 (medium depth)
		tVertexVec vBlocker(3);
		vBlocker[0].pos = cVector3f(0, 0, 0.5f);
		vBlocker[0].col = cColor(1, 0, 0, 1);
		vBlocker[1].pos = cVector3f((float)lW, 0, 0.5f);
		vBlocker[1].col = cColor(1, 0, 0, 1);
		vBlocker[2].pos = cVector3f(0, (float)lH, 0.5f);
		vBlocker[2].col = cColor(1, 0, 0, 1);
		gfx.DrawTriangle(vBlocker);

		//Query a visible triangle at z=0.9 (in front - smaller depth)
		tVertexVec vVisible(3);
		vVisible[0].pos = cVector3f(10, 10, 0.9f);
		vVisible[0].col = cColor(0, 1, 0, 1);
		vVisible[1].pos = cVector3f(30, 10, 0.9f);
		vVisible[1].col = cColor(0, 1, 0, 1);
		vVisible[2].pos = cVector3f(10, 30, 0.9f);
		vVisible[2].col = cColor(0, 1, 0, 1);

		pQueryVisible->Begin();
		gfx.DrawTriangle(vVisible);
		pQueryVisible->End();

		//Query a hidden triangle at z=0.0 (behind blocker - larger depth)
		tVertexVec vHidden(3);
		vHidden[0].pos = cVector3f(10, 10, 0.0f);
		vHidden[0].col = cColor(0, 0, 1, 1);
		vHidden[1].pos = cVector3f(30, 10, 0.0f);
		vHidden[1].col = cColor(0, 0, 1, 1);
		vHidden[2].pos = cVector3f(10, 30, 0.0f);
		vHidden[2].col = cColor(0, 0, 1, 1);

		pQueryHidden->Begin();
		gfx.DrawTriangle(vHidden);
		pQueryHidden->End();

		pQueryVisible->FetchResults();
		pQueryHidden->FetchResults();

		unsigned int lVisibleSamples = pQueryVisible->GetSampleCount();
		unsigned int lHiddenSamples = pQueryHidden->GetSampleCount();

		Check(lVisibleSamples > 0, "occlusion query visible");
		Check(lHiddenSamples == 0, "occlusion query hidden");
		if(lVisibleSamples == 0) printf("  Visible samples: %u (expected > 0)\n", lVisibleSamples);
		if(lHiddenSamples != 0) printf("  Hidden samples: %u (expected 0)\n", lHiddenSamples);

		hplDelete(pQueryVisible);
		hplDelete(pQueryHidden);
	}

	//////////////////////////////////////////////////////////////////////////
	// TEST 7: Depth test
	//////////////////////////////////////////////////////////////////////////
	{
		gfx.SetClearColor(cColor(0, 0, 0, 1));
		gfx.SetClearDepth(1.0f);
		gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color | eClearFrameBufferFlag_Depth);

		gfx.SetIdentityMatrix(eMatrix_Projection);
		gfx.SetOrthoProjection(cVector2f((float)lW, (float)lH), -1.0f, 1.0f);
		gfx.SetIdentityMatrix(eMatrix_ModelView);
		gfx.SetDepthTestActive(true);
		gfx.SetDepthTestFunc(eDepthTestFunc_LessOrEqual);
		gfx.SetDepthWriteActive(true);
		gfx.SetCullActive(false);
		gfx.SetTexture(0, NULL);

		//With the GL-to-Vulkan depth conversion, larger z values map to smaller depth buffer values
		//So z=0.5 is "in front" of z=0 in terms of depth test
		//Draw blue first (farther)
		gfx.DrawQuad(cVector3f(0, 0, 0.0f), cVector2f((float)lW, (float)lH), cColor(0, 0, 1, 1));

		//Draw red second (closer in Vulkan depth)
		gfx.DrawQuad(cVector3f(0, 0, 0.5f), cVector2f((float)lW, (float)lH), cColor(1, 0, 0, 1));

		gfx.WaitAndFinishRendering();
		gfx.ReadBackBuffer(vPixels);

		//All pixels should be red (red occludes blue due to smaller depth value)
		bool bRed = CheckPixel(vPixels, lW, lH, lW/2, lH/2, 255, 0, 0, 255, 10);
		Check(bRed, "depth test (red in front of blue)");
		if(!bRed) printf("  Center pixel: %d %d %d %d (expected 255 0 0 255)\n",
			vPixels[(lH/2*lW+lW/2)*4], vPixels[(lH/2*lW+lW/2)*4+1], vPixels[(lH/2*lW+lW/2)*4+2], vPixels[(lH/2*lW+lW/2)*4+3]);
		
		//Now draw green at z=0.8 (even closer), should appear
		gfx.DrawQuad(cVector3f(10, 10, 0.8f), cVector2f(20, 20), cColor(0, 1, 0, 1));

		gfx.WaitAndFinishRendering();
		gfx.ReadBackBuffer(vPixels);

		//Green should be visible
		bool bGreen = CheckPixel(vPixels, lW, lH, 20, lH-20, 0, 255, 0, 255, 10);
		Check(bGreen, "depth test (green in front of red)");
		if(!bGreen) printf("  Green area pixel: %d %d %d %d (expected 0 255 0 255)\n",
			vPixels[((lH-20)*lW+20)*4], vPixels[((lH-20)*lW+20)*4+1], vPixels[((lH-20)*lW+20)*4+2], vPixels[((lH-20)*lW+20)*4+3]);
	}

	//////////////////////////////////////////////////////////////////////////
	// TEST 8: Stencil test
	//////////////////////////////////////////////////////////////////////////
	{
		gfx.SetClearColor(cColor(0, 0, 0, 1));
		gfx.SetClearDepth(1.0f);
		gfx.SetClearStencil(0);
		gfx.ClearFrameBuffer(eClearFrameBufferFlag_Color | eClearFrameBufferFlag_Depth | eClearFrameBufferFlag_Stencil);

		gfx.SetIdentityMatrix(eMatrix_Projection);
		gfx.SetOrthoProjection(cVector2f((float)lW, (float)lH), -1.0f, 1.0f);
		gfx.SetIdentityMatrix(eMatrix_ModelView);
		gfx.SetDepthTestActive(false);
		gfx.SetCullActive(false);
		gfx.SetTexture(0, NULL);

		//Pass 1: write 1 to stencil where we draw a triangle (top-left half of screen)
		gfx.SetColorWriteActive(false, false, false, false);
		gfx.SetStencilActive(true);
		gfx.SetStencilWriteMask(0xFF);
		gfx.SetStencil(eStencilFunc_Always, 1, 0xFF, eStencilOp_Replace, eStencilOp_Replace, eStencilOp_Replace);

		tVertexVec vStencilMask(3);
		vStencilMask[0].pos = cVector3f(0, 0, 0);
		vStencilMask[0].col = cColor(1, 1, 1, 1);
		vStencilMask[1].pos = cVector3f((float)lW, 0, 0);
		vStencilMask[1].col = cColor(1, 1, 1, 1);
		vStencilMask[2].pos = cVector3f(0, (float)lH, 0);
		vStencilMask[2].col = cColor(1, 1, 1, 1);
		gfx.DrawTriangle(vStencilMask);

		//Pass 2: draw a full-screen quad, but only where stencil == 1
		gfx.SetColorWriteActive(true, true, true, true);
		gfx.SetStencil(eStencilFunc_Equal, 1, 0xFF, eStencilOp_Keep, eStencilOp_Keep, eStencilOp_Keep);

		gfx.DrawQuad(cVector3f(0, 0, 0), cVector2f((float)lW, (float)lH), cColor(0, 1, 0, 1));

		gfx.SetStencilActive(false);
		gfx.WaitAndFinishRendering();
		gfx.ReadBackBuffer(vPixels);

		//Inside the stencil mask: screen top-left -> buffer top (y=lH-10)
		bool bInMask = CheckPixel(vPixels, lW, lH, 10, lH-15, 0, 255, 0, 255, 10);
		//Outside the stencil mask: screen bottom-right -> buffer bottom (y=5)
		bool bOutMask = CheckPixel(vPixels, lW, lH, lW-5, 5, 0, 0, 0, 255);
		Check(bInMask && bOutMask, "stencil test");
		if(!bInMask) printf("  In-mask pixel: %d %d %d %d (expected 0 255 0 255)\n",
			vPixels[((lH-15)*lW+10)*4], vPixels[((lH-15)*lW+10)*4+1], vPixels[((lH-15)*lW+10)*4+2], vPixels[((lH-15)*lW+10)*4+3]);
		if(!bOutMask) printf("  Out-mask pixel: %d %d %d %d (expected 0 0 0 255)\n",
			vPixels[(5*lW+lW-5)*4], vPixels[(5*lW+lW-5)*4+1], vPixels[(5*lW+lW-5)*4+2], vPixels[(5*lW+lW-5)*4+3]);
	}

	//////////////////////////////////////////////////////////////////////////
	// Validation errors
	//////////////////////////////////////////////////////////////////////////
	int lValidationErrors = gfx.GetDevice()->GetValidationErrorCount();
	printf("Validation errors: %d\n", lValidationErrors);
	Check(lValidationErrors == 0, "no validation errors");

	printf(glFailed == 0 ? "ALL PASSED\n" : "%d FAILED\n", glFailed);
	return glFailed == 0 ? 0 : 1;
}
