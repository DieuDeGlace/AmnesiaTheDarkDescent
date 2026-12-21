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

//Renderer test: draws with the Vulkan backend into an offscreen back buffer (no window) and checks the pixels.
//Run with no arguments. Exit code 0 = pass, any validation error is a failure.

#include "impl/vulkan/LowLevelGraphicsVulkan.h"
#include "system/LowLevelSystem.h"
#include "system/String.h"
#include "math/Math.h"
#include "graphics/Bitmap.h"
#include "graphics/Texture.h"
#include "graphics/FrameBuffer.h"
#include "graphics/OcclusionQuery.h"
#include "graphics/VertexBuffer.h"
#include "graphics/GPUProgram.h"
#include "graphics/GPUShader.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace hpl;

//The engine's own entry point (WinMain) calls this. The test is a console program with its own
//main, so this is never called, it is only needed to link the engine library.
int hplMain(const tString &asCommandLine){ return 0;}

//-----------------------------------------------------------------------

static const int glSize = 64;	//Width and height of the back buffer
static const float gfSize = 64.0f;

static const cColor gBlack(0,0,0,1);
static const cColor gWhite(1,1,1,1);
static const cColor gRed(1,0,0,1);
static const cColor gGreen(0,1,0,1);
static const cColor gBlue(0,0,1,1);

static int glFailures = 0;
static cLowLevelGraphicsVulkan *gpGfx = NULL;
static std::vector<unsigned char> gvPixels;

//-----------------------------------------------------------------------

static void Check(bool abX, const char *asWhat)
{
	printf("%s %s\n", abX ? "PASS" : "FAIL", asWhat);
	if(abX==false) ++glFailures;
}

//-----------------------------------------------------------------------

//Pixel in screen coordinates, y=0 is the top like in SetOrthoProjection (the back buffer has the bottom row first)
static const unsigned char* GetPixel(int alX, int alY)
{
	return &gvPixels[((glSize-1 - alY)*glSize + alX)*4];
}

static bool PixelIs(int alX, int alY, const cColor& aColor)
{
	const unsigned char *pPixel = GetPixel(alX, alY);
	const float vExpected[4] = { aColor.r, aColor.g, aColor.b, aColor.a };
	for(int i=0; i<4; ++i)
	{
		if(abs((int)pPixel[i] - (int)(vExpected[i]*255.0f + 0.5f)) > 3) return false;
	}
	return true;
}

static void CheckPixel(int alX, int alY, const cColor& aColor, const char *asWhat)
{
	bool bOk = PixelIs(alX, alY, aColor);
	Check(bOk, asWhat);
	if(bOk==false)
	{
		const unsigned char *pPixel = GetPixel(alX, alY);
		printf("  Pixel %d,%d is %d %d %d %d, expected %.0f %.0f %.0f %.0f\n", alX, alY, pPixel[0], pPixel[1], pPixel[2], pPixel[3],
				aColor.r*255, aColor.g*255, aColor.b*255, aColor.a*255);
	}
}

static void ReadScreen()
{
	if(gpGfx->ReadBackBuffer(gvPixels)==false) Check(false, "read back buffer");
}

//-----------------------------------------------------------------------

//Known state and a cleared screen, done before each test
static void ResetScreen(const cColor& aColor=gBlack)
{
	gpGfx->SetCurrentFrameBuffer(NULL);
	gpGfx->SetOrthoProjection(cVector2f(gfSize, gfSize), -1.0f, 1.0f);
	gpGfx->SetIdentityMatrix(eMatrix_ModelView);
	gpGfx->SetIdentityMatrix(eMatrix_Texture);

	gpGfx->SetTexture(0, NULL);
	gpGfx->SetCullActive(false);
	gpGfx->SetDepthTestActive(false);
	gpGfx->SetDepthWriteActive(true);
	gpGfx->SetDepthTestFunc(eDepthTestFunc_LessOrEqual);
	gpGfx->SetStencilActive(false);
	gpGfx->SetBlendActive(false);
	gpGfx->SetScissorActive(false);
	gpGfx->SetColorWriteActive(true, true, true, true);

	gpGfx->SetClearColor(aColor);
	gpGfx->SetClearDepth(1.0f);
	gpGfx->SetClearStencil(0);
	gpGfx->ClearFrameBuffer(eClearFrameBufferFlag_Color | eClearFrameBufferFlag_Depth | eClearFrameBufferFlag_Stencil);
}

static void DrawTri(const cVector3f& avPos0, const cVector3f& avPos1, const cVector3f& avPos2, const cColor& aColor)
{
	tVertexVec vVtx(3);
	vVtx[0].pos = avPos0;
	vVtx[1].pos = avPos1;
	vVtx[2].pos = avPos2;
	for(int i=0; i<3; ++i) vVtx[i].col = aColor;
	gpGfx->DrawTriangle(vVtx);
}

static iTexture* CreateTestTexture(int alWidth, int alHeight, unsigned char *apData, bool abMipMaps)
{
	iTexture *pTex = gpGfx->CreateTexture("Test", eTextureType_2D, apData ? eTextureUsage_Normal : eTextureUsage_RenderTarget);
	pTex->SetUseMipMaps(abMipMaps);
	pTex->CreateFromRawData(cVector3l(alWidth, alHeight, 1), ePixelFormat_RGBA, apData);
	pTex->SetFilter(eTextureFilter_Nearest);
	pTex->SetWrapSTR(eTextureWrap_ClampToEdge);
	return pTex;
}

//A quad as 4 vertices and 4 indices
static iVertexBuffer* CreateQuadBuffer(eVertexBufferUsageType aUsage, const cVector2f& avPos, const cVector2f& avSize, const cColor& aColor)
{
	iVertexBuffer *pVtxBuffer = gpGfx->CreateVertexBuffer(eVertexBufferType_Hardware, eVertexBufferDrawType_Quad, aUsage, 4, 4);
	pVtxBuffer->CreateElementArray(eVertexBufferElement_Position, eVertexBufferElementFormat_Float, 4);
	pVtxBuffer->CreateElementArray(eVertexBufferElement_Color0, eVertexBufferElementFormat_Float, 4);

	pVtxBuffer->AddVertexVec3f(eVertexBufferElement_Position, cVector3f(avPos.x, avPos.y, 0));
	pVtxBuffer->AddVertexVec3f(eVertexBufferElement_Position, cVector3f(avPos.x+avSize.x, avPos.y, 0));
	pVtxBuffer->AddVertexVec3f(eVertexBufferElement_Position, cVector3f(avPos.x+avSize.x, avPos.y+avSize.y, 0));
	pVtxBuffer->AddVertexVec3f(eVertexBufferElement_Position, cVector3f(avPos.x, avPos.y+avSize.y, 0));
	for(int i=0; i<4; ++i)
	{
		pVtxBuffer->AddVertexColor(eVertexBufferElement_Color0, aColor);
		pVtxBuffer->AddIndex(i);
	}
	pVtxBuffer->Compile(0);
	return pVtxBuffer;
}

static void SetBufferColor(iVertexBuffer *apVtxBuffer, const cColor& aColor)
{
	float *pColor = apVtxBuffer->GetFloatArray(eVertexBufferElement_Color0);
	for(int i=0; i<4; ++i, pColor+=4)
	{
		pColor[0] = aColor.r; pColor[1] = aColor.g; pColor[2] = aColor.b; pColor[3] = aColor.a;
	}
	apVtxBuffer->UpdateData(eVertexElementFlag_Color0, false);
}

//-----------------------------------------------------------------------

static void TestClearAndDraw()
{
	ResetScreen(cColor(0.5f, 0.25f, 0.75f, 1));
	ReadScreen();
	CheckPixel(0, 0, cColor(0.5f, 0.25f, 0.75f, 1), "clear color");

	ResetScreen();
	DrawTri(cVector3f(0,0,0), cVector3f(32,0,0), cVector3f(0,32,0), gRed);
	ReadScreen();
	CheckPixel(2, 2, gRed, "triangle, top left is covered");
	CheckPixel(2, 61, gBlack, "triangle, bottom left is not covered");

	//Only the area inside the scissor is cleared and drawn
	ResetScreen();
	gpGfx->SetScissorActive(true);
	gpGfx->SetScissorRect(cVector2l(0,0), cVector2l(32,16));
	gpGfx->SetClearColor(gBlue);
	gpGfx->ClearFrameBuffer(eClearFrameBufferFlag_Color);
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(16,64), gGreen);
	ReadScreen();
	CheckPixel(4, 4, gGreen, "scissor, draw inside");
	CheckPixel(24, 4, gBlue, "scissor, clear inside");
	CheckPixel(4, 40, gBlack, "scissor, outside");
}

//-----------------------------------------------------------------------

static void TestCulling()
{
	//Same as OpenGL with glCullFace(GL_BACK) and the glFrontFace that SetCullMode picks
	for(int i=0; i<2; ++i)
	{
		bool bClockwise = i==0;
		ResetScreen();
		gpGfx->SetCullActive(true);
		gpGfx->SetCullMode(bClockwise ? eCullMode_Clockwise : eCullMode_CounterClockwise);

		//Clockwise on the screen to the left, counter clockwise to the right
		DrawTri(cVector3f(0,0,0), cVector3f(30,0,0), cVector3f(0,60,0), gGreen);
		DrawTri(cVector3f(32,0,0), cVector3f(32,60,0), cVector3f(62,0,0), gBlue);
		ReadScreen();

		CheckPixel(4, 4, bClockwise ? gBlack : gGreen, bClockwise ? "cull clockwise, clockwise triangle" : "cull counter clockwise, clockwise triangle");
		CheckPixel(36, 4, bClockwise ? gBlue : gBlack, bClockwise ? "cull clockwise, counter clockwise triangle" : "cull counter clockwise, counter clockwise triangle");
	}
}

//-----------------------------------------------------------------------

static void TestTextures()
{
	unsigned char vData[16] = {
		255,0,0,255,	0,255,0,255,
		0,0,255,255,	255,255,255,255 };
	iTexture *pTex = CreateTestTexture(2, 2, vData, false);

	ResetScreen();
	gpGfx->SetTexture(0, pTex);
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(gfSize, gfSize));
	ReadScreen();
	CheckPixel(8, 8, gRed, "texture, coord 0,0");
	CheckPixel(56, 8, gGreen, "texture, coord 1,0");
	CheckPixel(8, 56, gBlue, "texture, coord 0,1");
	CheckPixel(56, 56, gWhite, "texture, coord 1,1");

	//Part of the texture changed in the middle of a frame, the first draw must keep the old data
	unsigned char vNew[4] = { 255,255,0,255 };
	ResetScreen();
	gpGfx->SetTexture(0, pTex);
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(32, gfSize), cVector2f(0,0), cVector2f(0.4f,0.4f));
	pTex->SetRawData(0, cVector3l(0,0,0), cVector3l(1,1,1), ePixelFormat_RGBA, vNew);
	gpGfx->DrawQuad(cVector3f(32,0,0), cVector2f(32, gfSize), cVector2f(0,0), cVector2f(0.4f,0.4f));
	ReadScreen();
	CheckPixel(8, 32, gRed, "texture update, draw before");
	CheckPixel(48, 32, cColor(1,1,0,1), "texture update, draw after");
	hplDelete(pTex);

	//Drawn at half size, so the second mip level (the average) is used
	unsigned char vChecker[16] = {
		255,255,255,255,	0,0,0,255,
		0,0,0,255,			255,255,255,255 };
	pTex = CreateTestTexture(2, 2, vChecker, true);
	ResetScreen(gRed);
	gpGfx->SetTexture(0, pTex);
	gpGfx->DrawQuad(cVector3f(10,10,0), cVector2f(1,1));
	ReadScreen();
	CheckPixel(10, 10, cColor(0.5f,0.5f,0.5f,1), "generated mipmap");
	hplDelete(pTex);
}

//-----------------------------------------------------------------------

static void TestFrameBuffer()
{
	iTexture *pTarget = CreateTestTexture(32, 32, NULL, false);
	iFrameBuffer *pFrameBuffer = gpGfx->CreateFrameBuffer("Test");
	pFrameBuffer->SetTexture2D(0, pTarget);
	Check(pFrameBuffer->CompileAndValidate(), "frame buffer compile");

	ResetScreen();
	gpGfx->SetCurrentFrameBuffer(pFrameBuffer);
	gpGfx->SetOrthoProjection(cVector2f(32,32), -1.0f, 1.0f);
	gpGfx->SetClearColor(gRed);
	gpGfx->ClearFrameBuffer(eClearFrameBufferFlag_Color);
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(32,16), gGreen);

	//The top row of the frame buffer is at texture coord y=1, like in OpenGL
	gpGfx->SetCurrentFrameBuffer(NULL);
	gpGfx->SetOrthoProjection(cVector2f(gfSize, gfSize), -1.0f, 1.0f);
	gpGfx->SetTexture(0, pTarget);
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(gfSize, gfSize), cVector2f(0,1), cVector2f(1,0));
	ReadScreen();
	CheckPixel(32, 8, gGreen, "render to texture, top");
	CheckPixel(32, 56, gRed, "render to texture, bottom");

	hplDelete(pFrameBuffer);
	hplDelete(pTarget);

	////////////////////////////
	// Copies of the back buffer
	iTexture *pCopy = CreateTestTexture(glSize, glSize, NULL, false);
	ResetScreen();
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(32,16), gBlue);
	gpGfx->CopyFrameBufferToTexure(pCopy, cVector2l(0,0), cVector2l(glSize, glSize));
	cBitmap *pBitmap = gpGfx->CopyFrameBufferToBitmap();

	ResetScreen(gRed);
	gpGfx->SetTexture(0, pCopy);
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(gfSize, gfSize), cVector2f(0,1), cVector2f(1,0));
	ReadScreen();
	CheckPixel(8, 8, gBlue, "copy to texture, drawn area");
	CheckPixel(48, 8, gBlack, "copy to texture, cleared area");

	const unsigned char *pData = pBitmap->GetData(0,0)->mpData + ((glSize-1 - 8)*glSize + 8)*4;
	Check(pData[0]==0 && pData[1]==0 && pData[2]==255, "copy to bitmap");

	hplDelete(pBitmap);
	hplDelete(pCopy);
}

//-----------------------------------------------------------------------

static void TestDepthAndStencil()
{
	//With glOrtho the camera looks along -z, so a larger z is nearer
	ResetScreen();
	gpGfx->SetDepthTestActive(true);
	gpGfx->DrawQuad(cVector3f(0,0,0.5f), cVector2f(gfSize, gfSize), gRed);
	gpGfx->DrawQuad(cVector3f(0,0,0.0f), cVector2f(32, gfSize), gBlue);
	gpGfx->DrawQuad(cVector3f(32,0,0.8f), cVector2f(32, gfSize), gGreen);
	ReadScreen();
	CheckPixel(8, 32, gRed, "depth test, behind");
	CheckPixel(48, 32, gGreen, "depth test, in front");

	//Mark the left half in the stencil, then draw where it is marked
	ResetScreen();
	gpGfx->SetStencilActive(true);
	gpGfx->SetStencilWriteMask(0xFF);
	gpGfx->SetStencil(eStencilFunc_Always, 1, 0xFF, eStencilOp_Replace, eStencilOp_Replace, eStencilOp_Replace);
	gpGfx->SetColorWriteActive(false, false, false, false);
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(32, gfSize), gRed);
	gpGfx->SetColorWriteActive(true, true, true, true);
	gpGfx->SetStencil(eStencilFunc_Equal, 1, 0xFF, eStencilOp_Keep, eStencilOp_Keep, eStencilOp_Keep);
	gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(gfSize, gfSize), gGreen);
	ReadScreen();
	CheckPixel(8, 32, gGreen, "stencil test, marked");
	CheckPixel(48, 32, gBlack, "stencil test, not marked");
}

//-----------------------------------------------------------------------

static bool WaitForQuery(iOcclusionQuery *apQuery)
{
	//The same way the engine waits
	for(int i=0; i<50000000; ++i)
	{
		if(apQuery->FetchResults()) return true;
	}
	return false;
}

static void TestOcclusionQueries()
{
	iOcclusionQuery *pVisible = gpGfx->CreateOcclusionQuery();
	iOcclusionQuery *pHidden = gpGfx->CreateOcclusionQuery();

	//First with the flush that the engine does after its queries, then without
	for(int i=0; i<2; ++i)
	{
		ResetScreen();
		gpGfx->SetDepthTestActive(true);
		gpGfx->DrawQuad(cVector3f(0,0,0.5f), cVector2f(gfSize, gfSize), gRed);

		pVisible->Begin();
		gpGfx->DrawQuad(cVector3f(8,8,0.9f), cVector2f(10,10), gGreen);
		pVisible->End();

		pHidden->Begin();
		gpGfx->DrawQuad(cVector3f(8,8,0.0f), cVector2f(10,10), gBlue);
		pHidden->End();

		if(i==0)	gpGfx->FlushRendering();
		else		Check(pVisible->FetchResults()==false, "occlusion query does not wait for the GPU");

		Check(WaitForQuery(pVisible) && WaitForQuery(pHidden), i==0 ? "occlusion query results after flush" : "occlusion query results without flush");
		Check(pVisible->GetSampleCount()==100, "occlusion query, visible");
		Check(pHidden->GetSampleCount()==0, "occlusion query, hidden");
	}

	//Drawing goes on after a flush with nothing lost
	ReadScreen();
	CheckPixel(12, 12, gGreen, "draws around a flush");

	//The engine reads some of the results in the next frame. Many parts, like a frame with a lot of objects
	ResetScreen();
	gpGfx->SetDepthTestActive(true);
	gpGfx->DrawQuad(cVector3f(0,0,0.5f), cVector2f(gfSize, gfSize), gRed);
	pVisible->Begin();
	gpGfx->DrawQuad(cVector3f(8,8,0.9f), cVector2f(10,10), gGreen);
	pVisible->End();
	pHidden->Begin();
	gpGfx->DrawQuad(cVector3f(8,8,0.0f), cVector2f(10,10), gBlue);
	pHidden->End();
	for(int i=0; i<100; ++i)
	{
		gpGfx->DrawQuad(cVector3f(30,30,0.9f), cVector2f(10,10), gWhite);
		gpGfx->FlushRendering();
	}
	gpGfx->SwapBuffers();

	ResetScreen();
	gpGfx->DrawQuad(cVector3f(0,0,0.5f), cVector2f(gfSize, gfSize), gRed);
	Check(WaitForQuery(pVisible) && WaitForQuery(pHidden), "occlusion query results in the next frame");
	Check(pVisible->GetSampleCount()==100, "occlusion query in the next frame, visible");
	Check(pHidden->GetSampleCount()==0, "occlusion query in the next frame, hidden");

	hplDelete(pVisible);
	hplDelete(pHidden);
}

//-----------------------------------------------------------------------

static void TestVertexBuffers()
{
	iVertexBuffer *pStatic = CreateQuadBuffer(eVertexBufferUsageType_Static, cVector2f(0,0), cVector2f(32, gfSize), gRed);
	iVertexBuffer *pDynamic = CreateQuadBuffer(eVertexBufferUsageType_Dynamic, cVector2f(32,0), cVector2f(16, gfSize), gGreen);

	ResetScreen();
	pStatic->Bind();
	pStatic->Draw();
	pStatic->UnBind();
	pDynamic->Bind();
	pDynamic->Draw();
	pDynamic->UnBind();
	ReadScreen();
	CheckPixel(8, 32, gRed, "static vertex buffer");
	CheckPixel(40, 32, gGreen, "dynamic vertex buffer");
	CheckPixel(56, 32, gBlack, "nothing outside the vertex buffers");

	//Changed, and more elements asked for than there are
	SetBufferColor(pStatic, gBlue);
	SetBufferColor(pDynamic, gWhite);
	pStatic->SetElementNum(1000);
	ResetScreen();
	pStatic->Draw();
	pDynamic->Draw();
	ReadScreen();
	CheckPixel(8, 32, gBlue, "static vertex buffer, updated");
	CheckPixel(40, 32, gWhite, "dynamic vertex buffer, updated");

	//A buffer with no indices draws nothing
	iVertexBuffer *pEmpty = gpGfx->CreateVertexBuffer(eVertexBufferType_Hardware, eVertexBufferDrawType_Quad, eVertexBufferUsageType_Static, 0, 0);
	pEmpty->CreateElementArray(eVertexBufferElement_Position, eVertexBufferElementFormat_Float, 4);
	pEmpty->Compile(0);
	pEmpty->Draw();
	pEmpty->SetElementNum(4);
	pEmpty->Draw();
	hplDelete(pEmpty);

	////////////////////////////
	// Fill the ring so the dynamic buffer ends up in an extra block. That block is destroyed by the read back,
	// the next draw has to write the data again and not use the destroyed block.
	ResetScreen();
	gpGfx->AllocRing(31*1024*1024);
	gpGfx->AllocRing(2*1024*1024);
	SetBufferColor(pDynamic, gRed);
	pDynamic->Draw();
	ReadScreen();
	CheckPixel(40, 32, gRed, "dynamic vertex buffer in an extra ring block");
	ResetScreen();
	pDynamic->Draw();
	ReadScreen();
	CheckPixel(40, 32, gRed, "dynamic vertex buffer after the extra block is gone");

	hplDelete(pStatic);
	hplDelete(pDynamic);
}

//-----------------------------------------------------------------------

static void TestVertexBufferCopy()
{
	//The engine copies mesh buffers while the renderers are created and when maps are loaded
	iVertexBuffer *pSrc = CreateQuadBuffer(eVertexBufferUsageType_Static, cVector2f(0,0), cVector2f(32, gfSize), gRed);
	iVertexBuffer *pHardware = pSrc->CreateCopy(eVertexBufferType_Hardware, eVertexBufferUsageType_Static, eFlagBit_All);
	iVertexBuffer *pSoftware = pSrc->CreateCopy(eVertexBufferType_Software, eVertexBufferUsageType_Dynamic,
												eVertexElementFlag_Position | eVertexElementFlag_Color0);
	iVertexBuffer *pPosOnly = pSrc->CreateCopy(eVertexBufferType_Hardware, eVertexBufferUsageType_Static, eVertexElementFlag_Position);

	Check(pHardware->GetVertexNum()==4 && pHardware->GetIndexNum()==4, "vertex buffer copy, size");
	Check(pHardware->GetType()==eVertexBufferType_Hardware && pSoftware->GetType()==eVertexBufferType_Software, "vertex buffer copy, type");
	Check(pPosOnly->GetFloatArray(eVertexBufferElement_Color0)==NULL, "vertex buffer copy, only the wanted elements");

	ResetScreen();
	pHardware->Draw();
	ReadScreen();
	CheckPixel(8, 32, gRed, "vertex buffer copy, hardware");

	ResetScreen();
	pSoftware->Draw();
	ReadScreen();
	CheckPixel(8, 32, gRed, "vertex buffer copy, software");

	//The copy has its own data
	SetBufferColor(pHardware, gBlue);
	ResetScreen();
	pHardware->Draw();
	ReadScreen();
	CheckPixel(8, 32, gBlue, "vertex buffer copy, changed");
	ResetScreen();
	pSrc->Draw();
	ReadScreen();
	CheckPixel(8, 32, gRed, "vertex buffer copy, source is not changed");

	hplDelete(pPosOnly);
	hplDelete(pSoftware);
	hplDelete(pHardware);
	hplDelete(pSrc);
}

//-----------------------------------------------------------------------

static void TestBatchAndLines()
{
	ResetScreen();
	cVertex vtx;
	vtx.col = gGreen;
	const cVector3f vPos[4] = { cVector3f(0,0,0), cVector3f(20,0,0), cVector3f(20,20,0), cVector3f(0,20,0) };
	const cVector3f vOffset(30,30,0);
	for(int i=0; i<4; ++i)
	{
		vtx.pos = vPos[i];
		gpGfx->AddVertexToBatch(&vtx, &vOffset);
		gpGfx->AddIndexToBatch(i);
	}
	gpGfx->FlushQuadBatch(eVtxBatchFlag_Position | eVtxBatchFlag_Color0);
	gpGfx->FlushQuadBatch(eVtxBatchFlag_Position | eVtxBatchFlag_Color0);	//Empty
	ReadScreen();
	CheckPixel(40, 40, gGreen, "quad batch, inside");
	CheckPixel(10, 10, gBlack, "quad batch, outside");

	//The version with 3 colors turns off texture and blending, so the line has the full color
	unsigned char vData[4] = { 0,0,0,0 };
	iTexture *pTex = CreateTestTexture(1, 1, vData, false);
	ResetScreen();
	gpGfx->SetTexture(0, pTex);
	gpGfx->SetBlendActive(true);
	gpGfx->SetBlendFunc(eBlendFunc_Zero, eBlendFunc_One);
	gpGfx->DrawSphere(cVector3f(32,32,0), 20, gRed, gGreen, gBlue);
	ReadScreen();
	int lBlueNum=0;
	for(int y=0; y<glSize; ++y)
	for(int x=0; x<glSize; ++x)
	{
		if(PixelIs(x, y, gBlue)) ++lBlueNum;
	}
	Check(lBlueNum > 50, "sphere with 3 colors");
	hplDelete(pTex);
}

//-----------------------------------------------------------------------

static void TestProgram()
{
	const char *sVtx =	"void main()\n{\n\tgl_Position = ftransform();\n\tgl_TexCoord[0] = gl_MultiTexCoord0;\n}\n";
	const char *sFrag =	"uniform vec4 avColor;\nuniform float afMul;\nuniform sampler2D aDiffuse;\n"
						"void main()\n{\n\tgl_FragColor = texture2D(aDiffuse, gl_TexCoord[0].xy) * vec4(avColor.xyz * afMul, avColor.w);\n}\n";

	iGpuShader *pVtxShader = gpGfx->CreateGpuShader("TestVtx", eGpuShaderType_Vertex);
	iGpuShader *pFragShader = gpGfx->CreateGpuShader("TestFrag", eGpuShaderType_Fragment);
	bool bCompiled = pVtxShader->CreateFromString(sVtx) && pFragShader->CreateFromString(sFrag);
	Check(bCompiled, "GLSL shaders compile");

	iGpuProgram *pProgram = gpGfx->CreateGpuProgram("Test");
	pProgram->SetShader(eGpuShaderType_Vertex, pVtxShader);
	pProgram->SetShader(eGpuShaderType_Fragment, pFragShader);
	bool bLinked = bCompiled && pProgram->Link();
	Check(bLinked, "GLSL program links");

	if(bLinked)
	{
		unsigned char vData[4] = { 255,255,0,255 };
		iTexture *pTex = CreateTestTexture(1, 1, vData, false);

		ResetScreen();
		pProgram->Bind();
		pProgram->SetSamplerToUnit("aDiffuse", 2);
		gpGfx->SetTexture(2, pTex);

		//Uniforms changed between draws in the same frame
		int lColorId = pProgram->GetVariableId("avColor");
		int lMulId = pProgram->GetVariableId("afMul");
		pProgram->SetColor4f(lColorId, cColor(1, 0.5f, 1, 1));
		pProgram->SetFloat(lMulId, 1.0f);
		gpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(32, gfSize));
		pProgram->SetFloat(lMulId, 0.5f);
		gpGfx->DrawQuad(cVector3f(32,0,0), cVector2f(32, gfSize));

		pProgram->UnBind();
		gpGfx->SetTexture(2, NULL);
		ReadScreen();
		CheckPixel(8, 32, cColor(1, 0.5f, 0, 1), "GLSL program, first uniforms");
		CheckPixel(48, 32, cColor(0.5f, 0.25f, 0, 1), "GLSL program, changed uniforms");
		hplDelete(pTex);
	}

	hplDelete(pProgram);
	hplDelete(pVtxShader);
	hplDelete(pFragShader);
}

//-----------------------------------------------------------------------

static void TestManyFrames()
{
	//More frames than there are in flight, with flushes in the middle
	iVertexBuffer *pDynamic = CreateQuadBuffer(eVertexBufferUsageType_Dynamic, cVector2f(0,0), cVector2f(gfSize, gfSize), gRed);
	for(int i=0; i<10; ++i)
	{
		ResetScreen();
		SetBufferColor(pDynamic, i%2 ? gGreen : gRed);
		pDynamic->Draw();
		gpGfx->FlushRendering();
		gpGfx->FlushRendering();
		gpGfx->SwapBuffers();
	}
	ReadScreen();
	CheckPixel(32, 32, gGreen, "last of many frames");
	hplDelete(pDynamic);
}

//-----------------------------------------------------------------------

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_render_test.log"));

	gpGfx = hplNew(cLowLevelGraphicsVulkan, ());
	if(gpGfx->InitOffscreen(glSize, glSize, true)==false)
	{
		printf("FAIL init\n");
		return 1;
	}

	TestClearAndDraw();
	TestCulling();
	TestTextures();
	TestFrameBuffer();
	TestDepthAndStencil();
	TestOcclusionQueries();
	TestVertexBuffers();
	TestVertexBufferCopy();
	TestBatchAndLines();
	TestProgram();
	TestManyFrames();

	int lValidationErrors = gpGfx->GetDevice()->GetValidationErrorCount();
	printf("Validation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");

	hplDelete(gpGfx);

	if(glFailures==0)	printf("ALL PASSED\n");
	else				printf("%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
