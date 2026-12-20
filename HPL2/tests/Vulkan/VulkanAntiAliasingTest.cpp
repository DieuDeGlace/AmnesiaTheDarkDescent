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

//Anti aliasing test: jagged edges get smooth, everything else stays as it is. Offscreen, no window. Exit code 0 = pass.
//Arguments, optional: <picture, raw RGBA 1920x1080> <file to save the result to>

#include "impl/vulkan/LowLevelGraphicsVulkan.h"
#include "graphics/AntiAliasing.h"
#include "graphics/Bitmap.h"
#include "graphics/FrameBuffer.h"
#include "graphics/Texture.h"
#include "system/LowLevelSystem.h"
#include "system/Platform.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace hpl;

int hplMain(const tString &asCommandLine){ return 0;}

static int glFailures = 0;

static void Check(bool abX, const char *asWhat)
{
	printf("%s %s\n", abX ? "PASS" : "FAIL", asWhat);
	if(abX==false) ++glFailures;
}

//////////////////////////////////////////////////////////////////////////
// PICTURE
//////////////////////////////////////////////////////////////////////////

typedef std::vector<float> tPixelVec;	//RGBA, 0-1

class cPicture
{
public:
	cPicture(cLowLevelGraphicsVulkan *apGfx, int alWidth, int alHeight) : mpGfx(apGfx), mvSize(alWidth, alHeight)
	{
		//The original, the one that is changed, and one that can be read
		const ePixelFormat vFormats[3] = { ePixelFormat_RGBA16, ePixelFormat_RGBA16, ePixelFormat_RGBA };
		for(int i=0; i<3; ++i)
		{
			mpTexture[i] = mpGfx->CreateTexture("Picture", eTextureType_Rect, eTextureUsage_RenderTarget);
			mpTexture[i]->SetUseMipMaps(false);
			mpTexture[i]->CreateFromRawData(cVector3l(alWidth, alHeight, 1), vFormats[i], NULL);
			mpBuffer[i] = mpGfx->CreateFrameBuffer("Picture");
			mpBuffer[i]->SetTexture2D(0, mpTexture[i]);
			mpBuffer[i]->CompileAndValidate();
		}
	}

	~cPicture()
	{
		mpGfx->SetCurrentFrameBuffer(NULL);
		for(int i=0; i<3; ++i){ hplDelete(mpBuffer[i]); hplDelete(mpTexture[i]);}
	}

	void Set(tPixelVec& avPixels)
	{
		mpTexture[0]->SetRawData(0, cVector3l(0), cVector3l(mvSize.x, mvSize.y, 1), ePixelFormat_RGBA16, &avPixels[0]);
	}

	void Render(bool abActive)
	{
		mpGfx->SetCurrentFrameBuffer(mpBuffer[0]);
		mpGfx->CopyFrameBufferToTexure(mpTexture[1], 0, mvSize, 0);
		if(abActive) mpGfx->GetAntiAliasing()->Render(mvSize, mpTexture[1]);
	}

	cBitmap* GetBitmap()
	{
		mpGfx->SetCurrentFrameBuffer(mpBuffer[1]);
		mpGfx->CopyFrameBufferToTexure(mpTexture[2], 0, mvSize, 0);
		mpGfx->SetCurrentFrameBuffer(mpBuffer[2]);
		return mpGfx->CopyFrameBufferToBitmap();
	}

	tPixelVec Get(tPixelVec& avPixels, bool abActive=true)
	{
		Set(avPixels);
		Render(abActive);
		cBitmap *pBitmap = GetBitmap();
		const unsigned char *pData = pBitmap->GetData(0,0)->mpData;
		tPixelVec vResult(mvSize.x * mvSize.y * 4);
		for(size_t i=0; i<vResult.size(); ++i) vResult[i] = pData[i] / 255.0f;
		hplDelete(pBitmap);
		return vResult;
	}

	cVector2l mvSize;

private:
	cLowLevelGraphicsVulkan *mpGfx;
	iTexture *mpTexture[3];
	iFrameBuffer *mpBuffer[3];
};

//----------------------------------------------------

/**
 * Bright on one side of a line through the middle. With many samples it is what the edge should look like.
 */
static tPixelVec CreateEdge(const cVector2l& avSize, float afAngle, int alSamples, float afOffset=0.13f)
{
	const float fX = -sinf(afAngle), fY = cosf(afAngle);
	tPixelVec vPixels(avSize.x * avSize.y * 4, 1.0f);
	for(int y=0; y<avSize.y; ++y)
	for(int x=0; x<avSize.x; ++x)
	{
		int lBright = 0;
		for(int i=0; i<alSamples*alSamples; ++i)
		{
			const float fPosX = x + (i % alSamples + 0.5f) / alSamples - avSize.x * 0.5f - afOffset;
			const float fPosY = y + (i / alSamples + 0.5f) / alSamples - avSize.y * 0.5f - afOffset * 0.3f;
			if(fPosX * fX + fPosY * fY > 0) ++lBright;
		}
		const float fBright = (float)lBright / (alSamples * alSamples);
		const float fColor = sqrtf(fBright * 0.64f + (1 - fBright) * 0.01f);	//Mixed as light
		for(int i=0; i<3; ++i) vPixels[(y * avSize.x + x) * 4 + i] = fColor;
	}
	return vPixels;
}

static float GetMaxDiff(const tPixelVec& avA, const tPixelVec& avB)
{
	float fMax = 0;
	for(size_t i=0; i<avA.size(); ++i) if(i % 4 != 3) fMax = fmaxf(fMax, fabsf(avA[i] - avB[i]));
	return fMax;
}

/**
 * The border is skipped, since nothing is known about what is outside
 */
static float GetError(const tPixelVec& avA, const tPixelVec& avB, const cVector2l& avSize)
{
	const int lBorder = 12;
	double fSum = 0;
	for(int y=lBorder; y<avSize.y-lBorder; ++y)
	for(int x=lBorder; x<avSize.x-lBorder; ++x)
	{
		const int lIdx = (y * avSize.x + x) * 4;
		fSum += (avA[lIdx] - avB[lIdx]) * (avA[lIdx] - avB[lIdx]);
	}
	return (float)sqrt(fSum / avSize.x);
}

//////////////////////////////////////////////////////////////////////////
// TESTS
//////////////////////////////////////////////////////////////////////////

static void RunTest(cLowLevelGraphicsVulkan *apGfx, const cVector2l& avSize)
{
	printf("%dx%d\n", avSize.x, avSize.y);
	cPicture picture(apGfx, avSize.x, avSize.y);

	////////////////////////////
	// Edges in all directions
	const float vAngles[] = { 3, 10, 25, 45, 60, 80, 87, 100, 135, 170, 177, 190, 225, 280, 350 };
	float fWorst = 0, fSum = 0;
	for(size_t i=0; i<sizeof(vAngles)/sizeof(float); ++i)
	{
		const float fAngle = vAngles[i] * 3.14159265f / 180;
		float fBefore = 0, fAfter = 0;
		for(int j=0; j<6; ++j)
		{
			const float fOffset = 0.07f + j * 0.25f;
			tPixelVec vJagged = CreateEdge(avSize, fAngle, 1, fOffset);
			tPixelVec vSmooth = CreateEdge(avSize, fAngle, 8, fOffset);
			fBefore += GetError(vJagged, vSmooth, avSize);
			fAfter += GetError(picture.Get(vJagged), vSmooth, avSize);
		}
		const float fLeft = fAfter / fBefore;
		printf("  %.0f degrees: %.0f%% of the jaggedness left\n", vAngles[i], fLeft * 100);
		fWorst = fmaxf(fWorst, fLeft);
		fSum += fLeft;
	}
	Check(fWorst < 0.85f && fSum / (sizeof(vAngles)/sizeof(float)) < 0.65f, "jagged edges get smooth");

	////////////////////////////
	// What must not change
	tPixelVec vPixels = CreateEdge(avSize, 0, 1);
	Check(GetMaxDiff(picture.Get(vPixels), picture.Get(vPixels, false)) == 0, "horizontal edge stays the same");
	vPixels = CreateEdge(avSize, 3.14159265f / 2, 1);
	Check(GetMaxDiff(picture.Get(vPixels), picture.Get(vPixels, false)) == 0, "vertical edge stays the same");

	for(size_t i=0; i<vPixels.size(); ++i)
	{
		const int lX = (int)(i / 4) % avSize.x, lY = (int)(i / 4) / avSize.x;
		vPixels[i] = 0.1f + 0.3f * lX / avSize.x + 0.02f * ((lX + lY) % 2);
	}
	Check(GetMaxDiff(picture.Get(vPixels), picture.Get(vPixels, false)) == 0, "gradients and faint details stay the same");

	////////////////////////////
	// More edges than there is room for
	for(size_t i=0; i<vPixels.size(); ++i) vPixels[i] = (rand() % 1001) / 1000.0f;
	tPixelVec vNoise = picture.Get(vPixels);
	for(size_t i=0; i<vPixels.size(); ++i)
	{
		const int lX = (int)(i / 4) % avSize.x, lY = (int)(i / 4) / avSize.x;
		vPixels[i] = (lX + lY * 2) % 7 < 3 ? 0.9f : 0.1f;
	}
	tPixelVec vLines = picture.Get(vPixels);
	float fMin = 1, fMax = 0;
	for(size_t i=0; i<vLines.size(); ++i) if(i % 4 != 3){ fMin = fminf(fMin, vLines[i]); fMax = fmaxf(fMax, vLines[i]);}
	Check(fMin > 0.09f && fMax < 0.91f, "many edges do not make new colors");

	vPixels = CreateEdge(avSize, 0.3f, 1);
	tPixelVec vFirst = picture.Get(vPixels);
	Check(GetMaxDiff(vFirst, picture.Get(vPixels)) < 0.005f, "the same picture always looks the same");
}

//----------------------------------------------------

static void RunBenchmark(cLowLevelGraphicsVulkan *apGfx, const char *asPicture, const char *asResult)
{
	cPicture picture(apGfx, 1920, 1080);
	const size_t lValues = 1920 * 1080 * 4;
	tPixelVec vPixels = CreateEdge(picture.mvSize, 0.3f, 1);
	if(asPicture)
	{
		std::vector<unsigned char> vData(lValues);
		FILE *pFile = fopen(asPicture, "rb");
		if(pFile==NULL || fread(&vData[0], 1, lValues, pFile) != lValues){ printf("FAIL could not read %s\n", asPicture); ++glFailures; }
		if(pFile) fclose(pFile);
		for(size_t i=0; i<lValues; ++i) vPixels[i] = vData[i] / 255.0f;
	}
	picture.Set(vPixels);

	float fEmpty = 0;
	for(int lRender=0; lRender<2; ++lRender)
	{
		const int lFrames = 200;
		const int lRepeats = 20;	//Else it only shows how fast the CPU is
		unsigned long lStart = 0;
		for(int i=0; i<lFrames+20; ++i)
		{
			if(i==20){ apGfx->GetDevice()->WaitIdle(); lStart = cPlatform::GetApplicationTime();}
			apGfx->GetCommandBuffer();
			for(int j=0; j<lRepeats; ++j) picture.Render(lRender != 0);
			apGfx->SetCurrentFrameBuffer(NULL);
			apGfx->SwapBuffers();
		}
		apGfx->GetDevice()->WaitIdle();
		float fTime = (float)(cPlatform::GetApplicationTime() - lStart) / (lFrames * lRepeats);
		if(lRender==0) fEmpty = fTime;
		else printf("1080p: %.2f ms\n", fTime - fEmpty);
	}

	if(asResult)
	{
		cBitmap *pBitmap = picture.GetBitmap();
		FILE *pFile = fopen(asResult, "wb");
		if(pFile)
		{
			fwrite(pBitmap->GetData(0,0)->mpData, 1, lValues, pFile);
			fclose(pFile);
		}
		hplDelete(pBitmap);
	}
}

//----------------------------------------------------

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_anti_aliasing_test.log"));

	for(int i = argc > 1 ? 1 : 0; i<2; ++i)
	{
		const bool bValidation = i==0;
		cLowLevelGraphicsVulkan *pGfx = hplNew(cLowLevelGraphicsVulkan, ());
		if(pGfx->InitOffscreen(64, 64, bValidation)==false || pGfx->GetAntiAliasing()==NULL)
		{
			printf("FAIL init\n");
			return 1;
		}

		if(bValidation)
		{
			RunTest(pGfx, cVector2l(256, 256));
			RunTest(pGfx, cVector2l(301, 187));		//Odd size, and the buffers must grow
			Check(pGfx->GetDevice()->GetValidationErrorCount()==0, "no validation errors");
		}
		else RunBenchmark(pGfx, argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
		hplDelete(pGfx);
	}

	if(glFailures==0)	printf("ALL PASSED\n");
	else				printf("%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
