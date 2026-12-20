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

//Tone mapping test: dark colors stay as they are, bright light gets less bright but not cut off.
//Offscreen, no window. Exit code 0 = pass.

#include "impl/vulkan/LowLevelGraphicsVulkan.h"
#include "graphics/Bitmap.h"
#include "graphics/FrameBuffer.h"
#include "graphics/Texture.h"
#include "graphics/ToneMapping.h"
#include "math/Math.h"
#include "system/LowLevelSystem.h"
#include "system/Platform.h"

#include <cmath>
#include <cstdio>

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

class cPicture
{
public:
	cPicture(cLowLevelGraphicsVulkan *apGfx, int alWidth, int alHeight) : mpGfx(apGfx), mvSize(alWidth, alHeight)
	{
		const ePixelFormat vFormats[2] = { ePixelFormat_RGBA16, ePixelFormat_RGBA };
		for(int i=0; i<2; ++i)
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
		for(int i=0; i<2; ++i){ hplDelete(mpBuffer[i]); hplDelete(mpTexture[i]);}
	}

	void Clear(const cColor& aColor)
	{
		mpGfx->SetCurrentFrameBuffer(mpBuffer[0]);
		mpGfx->SetClearColor(aColor);
		mpGfx->ClearFrameBuffer(eClearFrameBufferFlag_Color);
	}

	void Blend(const cColor& aColor, eBlendFunc aSrc, eBlendFunc aDest)
	{
		mpGfx->SetCurrentFrameBuffer(mpBuffer[0]);
		mpGfx->SetTexture(0, NULL);
		mpGfx->SetIdentityMatrix(eMatrix_ModelView);
		mpGfx->SetIdentityMatrix(eMatrix_Projection);
		mpGfx->SetDepthTestActive(false);
		mpGfx->SetCullActive(false);
		mpGfx->SetBlendActive(true);
		mpGfx->SetBlendFunc(aSrc, aDest);
		mpGfx->DrawQuad(cVector3f(-1,-1,0), cVector2f(2,2), aColor);
		mpGfx->SetBlendActive(false);
	}

	void ToneMap(bool abActive)
	{
		mpGfx->GetToneMapping()->SetActive(abActive);
		mpGfx->GetToneMapping()->Render(mvSize, mpTexture[0]);
	}

	/**
	 * Color of the last pixel, 0-1
	 */
	cColor Get()
	{
		mpGfx->SetCurrentFrameBuffer(mpBuffer[0]);
		mpGfx->CopyFrameBufferToTexure(mpTexture[1], 0, mvSize, 0);
		mpGfx->SetCurrentFrameBuffer(mpBuffer[1]);
		cBitmap *pBitmap = mpGfx->CopyFrameBufferToBitmap();
		const unsigned char *pPixel = pBitmap->GetData(0,0)->mpData + (mvSize.x*mvSize.y - 1)*4;
		cColor color(pPixel[0]/255.0f, pPixel[1]/255.0f, pPixel[2]/255.0f, pPixel[3]/255.0f);
		hplDelete(pBitmap);
		return color;
	}

	float GetMapped(float afX, bool abActive=true)
	{
		Clear(cColor(afX, 1));
		ToneMap(abActive);
		return Get().r;
	}

private:
	cLowLevelGraphicsVulkan *mpGfx;
	cVector2l mvSize;
	iTexture *mpTexture[2];
	iFrameBuffer *mpBuffer[2];
};

//////////////////////////////////////////////////////////////////////////
// TESTS
//////////////////////////////////////////////////////////////////////////

static void RunTest(cLowLevelGraphicsVulkan *apGfx)
{
	cPicture picture(apGfx, 61, 35);

	////////////////////////////
	// Curve
	const float vLevels[] = { 0, 0.02f, 0.05f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.7f, 0.85f, 1, 1.5f, 2, 3, 4 };
	float fMaxDiff = 0, fPrev = -1;
	bool bRises = true;
	for(size_t i=0; i<sizeof(vLevels)/sizeof(float); ++i)
	{
		float fMapped = picture.GetMapped(vLevels[i]);
		printf("  %.2f -> %.3f\n", vLevels[i], fMapped);
		if(vLevels[i] <= 0.3f) fMaxDiff = cMath::Max(fMaxDiff, fabsf(fMapped - vLevels[i]));
		if(fMapped <= fPrev) bRises = false;
		fPrev = fMapped;
	}
	Check(fMaxDiff < 0.01f, "dark colors stay the same");
	Check(bRises, "brighter light is always brighter, up to 4 times white");
	Check(fabsf(picture.GetMapped(50) - 0.85f) < 0.005f, "the brightest light is as bright as it is set to");
	apGfx->GetToneMapping()->SetMaxBrightness(1);
	Check(fabsf(picture.GetMapped(0.2f) - 0.2f) < 0.005f && picture.GetMapped(50) > 0.99f, "dark colors do not depend on the max brightness");
	apGfx->GetToneMapping()->SetMaxBrightness(0.85f);

	Check(fabsf(picture.GetMapped(0.7f, false) - 0.7f) < 0.005f && picture.GetMapped(2, false) > 0.99f, "not active, only cut off at white");

	////////////////////////////
	// Colors
	picture.Clear(cColor(2.0f, 1.2f, 0.4f, 1));
	picture.ToneMap(true);
	cColor color = picture.Get();
	printf("  orange light 2.0 1.2 0.4 -> %.2f %.2f %.2f\n", color.r, color.g, color.b);
	Check(color.r > color.g + 0.05f && color.g > color.b + 0.2f, "bright flames keep their color");

	////////////////////////////
	// Blending to a float buffer
	picture.Clear(cColor(0.5f, 1));
	picture.Blend(cColor(0.75f, 1), eBlendFunc_One, eBlendFunc_One);
	picture.Blend(cColor(0.5f, 1), eBlendFunc_Zero, eBlendFunc_SrcColor);
	Check(fabsf(picture.Get().r - 0.625f) < 0.01f, "light above white is not lost when blending");

	//Same as the bloom does on top of the brightest color
	picture.Clear(cColor(0.85f, 1));
	picture.Blend(cColor(0.61f, 1), eBlendFunc_One, eBlendFunc_OneMinusSrcColor);
	Check(fabsf(picture.Get().r - 0.94f) < 0.01f, "bloom does not make the brightest light white");

	picture.Clear(cColor(0.5f, 1));
	picture.Blend(cColor(0.25f, 0.25f, 0.25f, 3), eBlendFunc_SrcAlpha, eBlendFunc_OneMinusSrcAlpha);
	Check(fabsf(picture.Get().r - 0.25f) < 0.01f, "alpha above one does not make light negative");
}

//----------------------------------------------------

static void RunBenchmark(cLowLevelGraphicsVulkan *apGfx)
{
	cPicture picture(apGfx, 1920, 1080);
	float fEmpty = 0;
	for(int lRender=0; lRender<2; ++lRender)
	{
		const int lFrames = 1000;
		unsigned long lStart = 0;
		for(int i=0; i<lFrames+20; ++i)
		{
			if(i==20){ apGfx->GetDevice()->WaitIdle(); lStart = cPlatform::GetApplicationTime();}
			apGfx->GetCommandBuffer();
			if(lRender) picture.ToneMap(true);
			apGfx->SetCurrentFrameBuffer(NULL);
			apGfx->SwapBuffers();
		}
		apGfx->GetDevice()->WaitIdle();
		float fTime = (float)(cPlatform::GetApplicationTime() - lStart) / lFrames;
		if(lRender==0) fEmpty = fTime;
		else printf("1080p: %.2f ms\n", fTime - fEmpty);
	}
}

//----------------------------------------------------

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_tone_mapping_test.log"));

	for(int i=0; i<2; ++i)
	{
		const bool bValidation = i==0;
		cLowLevelGraphicsVulkan *pGfx = hplNew(cLowLevelGraphicsVulkan, ());
		if(pGfx->InitOffscreen(64, 64, bValidation)==false)
		{
			printf("FAIL init\n");
			return 1;
		}

		if(bValidation)
		{
			RunTest(pGfx);
			Check(pGfx->GetDevice()->GetValidationErrorCount()==0, "no validation errors");
		}
		else RunBenchmark(pGfx);
		hplDelete(pGfx);
	}

	if(glFailures==0)	printf("ALL PASSED\n");
	else				printf("%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
