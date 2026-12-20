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
#include "math/Math.h"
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

	/**
	 * A new frame seen with the camera
	 */
	tPixelVec GetNext(tPixelVec& avPixels, const cAntiAliasingCamera& aCamera)
	{
		mpGfx->SwapBuffers();
		mpGfx->GetCommandBuffer();
		Set(avPixels);
		Render(false);
		RenderWithCamera(aCamera);
		return Read();
	}

	void RenderWithCamera(const cAntiAliasingCamera& aCamera)
	{
		mpGfx->GetAntiAliasing()->Render(mvSize, mpTexture[1], &aCamera);
	}

	tPixelVec Get(tPixelVec& avPixels, bool abActive=true)
	{
		Set(avPixels);
		Render(abActive);
		return Read();
	}

	tPixelVec Read()
	{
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

//////////////////////////////////////////////////////////////////////////
// MOVING PICTURES
//////////////////////////////////////////////////////////////////////////

static const float gfFarPlane = 100;
static const float gfBoxDistance = 2;

/**
 * Walls with bars in front of them, fine patterns and a box that moves by itself
 */
class cMovingScene
{
public:
	cMovingScene() : mvSize(320, 180), mvCamera(0), mfAngle(0), mfBoxPos(-100) {}

	float Trace(float afX, float afY, float *apDistance)
	{
		const float fAspect = (float)mvSize.y / mvSize.x;
		const float fDirX = afX / mvSize.x * 2 - 1, fDirY = (afY / mvSize.y * 2 - 1) * fAspect;
		const float fCos = cosf(mfAngle), fSin = sinf(mfAngle);
		const float fWorldX = fDirX * fCos - fSin, fWorldZ = -fDirX * fSin - fCos;	//Turned around y, z is negative

		////////////////////////////
		// The box is always at the same distance from the start
		float fT = (-gfBoxDistance - mvCamera.z) / fWorldZ;
		float fX = mvCamera.x + fWorldX * fT, fY = mvCamera.y + fDirY * fT;
		if(fabsf(fX - mfBoxPos) < 0.4f && fabsf(fY) < 0.4f){ *apDistance = fT; return 0.9f;}

		//Bars that lean a bit. The upper ones are thinner than a pixel.
		fT = (-4 - mvCamera.z) / fWorldZ;
		fX = mvCamera.x + fWorldX * fT; fY = mvCamera.y + fDirY * fT;
		const float fBar = fX + fY * 0.1f;
		if(fY > 0 && fabsf(fBar - floorf(fBar / 0.4f + 0.5f) * 0.4f) < (fY < 1.125f ? 0.022f : 0.008f)){ *apDistance = fT; return 0.7f;}

		//Wall with a soft pattern
		fT = (-8 - mvCamera.z) / fWorldZ;
		fX = mvCamera.x + fWorldX * fT; fY = mvCamera.y + fDirY * fT;
		*apDistance = fT;
		return 0.3f + (fY < 0 ? 0.15f * sinf(fX * 6.2831853f / (8 * 2.0f / mvSize.x * 5)) : 0);	//5 pixels wide
	}

	void Create(int alSamples, tPixelVec *apColor, std::vector<unsigned char> *apDepth)
	{
		apColor->assign(mvSize.x * mvSize.y * 4, 1.0f);
		if(apDepth) apDepth->assign(mvSize.x * mvSize.y * 4, 0);
		for(int y=0; y<mvSize.y; ++y)
		for(int x=0; x<mvSize.x; ++x)
		{
			const int lIdx = (y * mvSize.x + x) * 4;
			float fSum = 0, fDistance = 0;
			for(int i=0; i<alSamples*alSamples; ++i)
			{
				const float fColor = Trace(x + (i % alSamples + 0.5f) / alSamples, y + (i / alSamples + 0.5f) / alSamples, &fDistance);
				fSum += fColor * fColor;
			}
			for(int i=0; i<3; ++i) (*apColor)[lIdx + i] = sqrtf(fSum / (alSamples * alSamples));
			if(apDepth)
			{
				const float fDepth = fDistance / gfFarPlane;
				float fY = fDepth * 255 - floorf(fDepth * 255), fZ = fDepth * 65025 - floorf(fDepth * 65025);
				(*apDepth)[lIdx + 0] = (unsigned char)((fDepth - fY / 255) * 255 + 0.5f);
				(*apDepth)[lIdx + 1] = (unsigned char)((fY - fZ / 255) * 255 + 0.5f);
				(*apDepth)[lIdx + 2] = (unsigned char)(fZ * 255 + 0.5f);
			}
		}
	}

	void GetCamera(cAntiAliasingCamera *apCamera)
	{
		cMatrixf mtxWorld = cMatrixf::Identity;
		mtxWorld.m[0][0] = cosf(mfAngle);	mtxWorld.m[0][2] = sinf(mfAngle);
		mtxWorld.m[2][0] = -sinf(mfAngle);	mtxWorld.m[2][2] = cosf(mfAngle);
		mtxWorld.SetTranslation(mvCamera);
		apCamera->m_mtxView = cMath::MatrixInverse(mtxWorld);
		apCamera->m_mtxProjection = cMatrixf::Identity;
		apCamera->m_mtxProjection.m[1][1] = (float)mvSize.x / mvSize.y;
		apCamera->mfFarPlane = gfFarPlane;
	}

	cVector2l mvSize;
	cVector3f mvCamera;
	float mfAngle;
	float mfBoxPos;
};

//----------------------------------------------------

/**
 * How much the part of the picture differs between two frames, when the perfect picture is taken away
 */
static float GetFlicker(const tPixelVec& avA, const tPixelVec& avRefA, const tPixelVec& avB, const tPixelVec& avRefB, const cVector2l& avSize, int alFirstRow, int alLastRow)
{
	double fSum = 0;
	for(int y=alFirstRow; y<alLastRow; ++y)
	for(int x=20; x<avSize.x-20; ++x)
	{
		const int lIdx = (y * avSize.x + x) * 4;
		const double fDiff = (avA[lIdx] - avRefA[lIdx]) - (avB[lIdx] - avRefB[lIdx]);
		fSum += fDiff * fDiff;
	}
	return (float)sqrt(fSum / (avSize.x * (alLastRow - alFirstRow)));
}

static float GetContrast(const tPixelVec& avPixels, const cVector2l& avSize, int alFirstRow, int alLastRow)
{
	double fSum = 0, fSum2 = 0;
	int lNum = 0;
	for(int y=alFirstRow; y<alLastRow; ++y)
	for(int x=20; x<avSize.x-20; ++x, ++lNum)
	{
		const double fX = avPixels[(y * avSize.x + x) * 4];
		fSum += fX;
		fSum2 += fX * fX;
	}
	return (float)sqrt(fSum2 / lNum - (fSum / lNum) * (fSum / lNum));
}

//----------------------------------------------------

static void RunTemporalTest(cLowLevelGraphicsVulkan *apGfx)
{
	cMovingScene scene;
	cPicture picture(apGfx, scene.mvSize.x, scene.mvSize.y);
	iTexture *pDepth = apGfx->CreateTexture("Depth", eTextureType_Rect, eTextureUsage_RenderTarget);
	pDepth->SetUseMipMaps(false);
	pDepth->CreateFromRawData(cVector3l(scene.mvSize.x, scene.mvSize.y, 1), ePixelFormat_RGBA, NULL);

	const char *vNames[4] = { "walking slowly", "turning slowly", "turning fast", "walking forward" };
	const int lFrames = 24;
	const int lHalf = scene.mvSize.y / 2;
	for(int lMove=0; lMove<4; ++lMove)
	{
		float vFlicker[2] = {0,0}, vThinFlicker[2] = {0,0}, vError[2] = {0,0}, vContrast[2] = {0,0};
		float fPerfectContrast = 0;
		for(int lActive=0; lActive<2; ++lActive)
		{
			apGfx->GetAntiAliasing()->SetTemporalActive(lActive != 0);
			apGfx->SwapBuffers();	//A frame without anything, so that it starts over
			apGfx->GetCommandBuffer();

			tPixelVec vPrev, vPrevPerfect, vPixels, vPerfect;
			std::vector<unsigned char> vDepth;
			cAntiAliasingCamera camera;
			for(int i=0; i<lFrames; ++i)
			{
				scene.mvCamera = cVector3f(lMove==0 ? i * 0.0073f : 0, 0, lMove==3 ? -i * 0.02f : 0);
				scene.mfAngle = lMove==1 ? i * 0.0017f : (lMove==2 ? i * 0.0431f : 0);
				scene.Create(1, &vPixels, &vDepth);
				scene.Create(6, &vPerfect, NULL);
				scene.GetCamera(&camera);
				camera.mpDepth = pDepth;
				pDepth->SetRawData(0, cVector3l(0), cVector3l(scene.mvSize.x, scene.mvSize.y, 1), ePixelFormat_RGBA, &vDepth[0]);

				tPixelVec vResult = picture.GetNext(vPixels, camera);
				if(i >= 8)
				{
					vFlicker[lActive] += GetFlicker(vResult, vPerfect, vPrev, vPrevPerfect, scene.mvSize, lHalf + 4, lHalf*3/2 - 8) / (lFrames - 8);
					vThinFlicker[lActive] += GetFlicker(vResult, vPerfect, vPrev, vPrevPerfect, scene.mvSize, lHalf*3/2 + 8, scene.mvSize.y - 4) / (lFrames - 8);
					vError[lActive] += GetError(vResult, vPerfect, scene.mvSize) / (lFrames - 8);
					vContrast[lActive] += GetContrast(vResult, scene.mvSize, 4, lHalf - 4) / (lFrames - 8);
					if(lActive) fPerfectContrast += GetContrast(vPerfect, scene.mvSize, 4, lHalf - 4) / (lFrames - 8);
				}
				vPrev = vResult;
				vPrevPerfect = vPerfect;
			}
		}
		const float fFlicker = vFlicker[1] / vFlicker[0], fThin = vThinFlicker[1] / vThinFlicker[0], fSharp = vContrast[1] / vContrast[0];
		printf("  %s: flicker of wide bars %.4f -> %.4f, thin bars %.4f -> %.4f, error %.0f%%, sharpness %.0f%% (perfect picture %.0f%%)\n", vNames[lMove], vFlicker[0], vFlicker[1], vThinFlicker[0], vThinFlicker[1],
				vError[1] / vError[0] * 100, fSharp * 100, fPerfectContrast / vContrast[0] * 100);
		Check(fFlicker < 1.15f && fThin < (lMove==2 ? 1.0f : 0.75f), "edges are steadier");
		Check(fSharp > 0.85f, "patterns stay sharp");
	}

	////////////////////////////
	// A box that moves in front of the wall, and then a cut to another place
	scene.mvCamera = cVector3f(0);
	scene.mfAngle = 0;
	float fMaxTrail = 0;
	tPixelVec vPixels, vLast;
	std::vector<unsigned char> vDepth;
	cAntiAliasingCamera camera;
	for(int i=0; i<12; ++i)
	{
		scene.mfBoxPos = -0.8f + i * 0.07f;
		if(i==11) scene.mvCamera = cVector3f(3.3f, 0, 1);
		scene.Create(1, &vPixels, &vDepth);
		scene.GetCamera(&camera);
		camera.mpDepth = pDepth;
		pDepth->SetRawData(0, cVector3l(0), cVector3l(scene.mvSize.x, scene.mvSize.y, 1), ePixelFormat_RGBA, &vDepth[0]);
		tPixelVec vResult = picture.GetNext(vPixels, camera);
		tPixelVec vNow = picture.Get(vPixels);

		//Pixels that are further than one from the box, so they can not be at its edge
		for(int y=2; y<scene.mvSize.y-2; ++y)
		for(int x=2; x<scene.mvSize.x-2; ++x)
		{
			bool bNearBox = false;
			for(int j=0; j<25; ++j) if(vPixels[((y + j/5 - 2) * scene.mvSize.x + x + j%5 - 2) * 4] > 0.8f) bNearBox = true;
			if(bNearBox==false) fMaxTrail = fmaxf(fMaxTrail, vResult[(y * scene.mvSize.x + x) * 4]);
		}
		if(i==11) Check(GetError(vResult, vNow, scene.mvSize) < 0.35f, "nothing is left after a cut");
	}
	printf("  brightest pixel away from the box: %.2f\n", fMaxTrail);
	Check(fMaxTrail < 0.72f, "moving things leave no trail");

	hplDelete(pDepth);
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

/**
 * The temporal part can only run once in a frame, so it is measured with 4 times as many pixels
 */
static void RunTemporalBenchmark(cLowLevelGraphicsVulkan *apGfx, bool abDetails)
{
	const int lScale = 2;
	cPicture picture(apGfx, 1920 * lScale, 1080 * lScale);
	tPixelVec vPixels = CreateEdge(picture.mvSize, 0.3f, 1);
	if(abDetails) for(size_t i=0; i<vPixels.size(); ++i) vPixels[i] = (rand() % 1001) / 1000.0f;
	picture.Set(vPixels);

	std::vector<unsigned char> vDepth(vPixels.size(), 20);
	cAntiAliasingCamera camera;
	camera.m_mtxProjection = cMatrixf::Identity;
	camera.m_mtxProjection.m[1][1] = 1920.0f / 1080.0f;
	camera.mfFarPlane = gfFarPlane;
	camera.mpDepth = apGfx->CreateTexture("Depth", eTextureType_Rect, eTextureUsage_RenderTarget);
	camera.mpDepth->SetUseMipMaps(false);
	camera.mpDepth->CreateFromRawData(cVector3l(picture.mvSize.x, picture.mvSize.y, 1), ePixelFormat_RGBA, &vDepth[0]);

	float vTime[2];
	for(int lRender=0; lRender<2; ++lRender)
	{
		apGfx->GetAntiAliasing()->SetTemporalActive(lRender != 0);
		const int lFrames = 500;
		unsigned long lStart = 0;
		for(int i=0; i<lFrames+20; ++i)
		{
			if(i==20){ apGfx->GetDevice()->WaitIdle(); lStart = cPlatform::GetApplicationTime();}
			apGfx->GetCommandBuffer();
			picture.Render(false);
			camera.m_mtxView = cMath::MatrixTranslate(cVector3f(i * 0.001f, 0, 0));
			picture.RenderWithCamera(camera);
			apGfx->SetCurrentFrameBuffer(NULL);
			apGfx->SwapBuffers();
		}
		apGfx->GetDevice()->WaitIdle();
		vTime[lRender] = (float)(cPlatform::GetApplicationTime() - lStart) / (lFrames * lScale * lScale);
	}
	printf("1080p, temporal part, %s: %.2f ms\n", abDetails ? "details everywhere" : "one edge", vTime[1] - vTime[0]);
	hplDelete(camera.mpDepth);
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
			RunTemporalTest(pGfx);
			Check(pGfx->GetDevice()->GetValidationErrorCount()==0, "no validation errors");
		}
		else
		{
			RunBenchmark(pGfx, argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
			for(int j=0; j<2; ++j) RunTemporalBenchmark(pGfx, j != 0);
		}
		hplDelete(pGfx);
	}

	if(glFailures==0)	printf("ALL PASSED\n");
	else				printf("%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
