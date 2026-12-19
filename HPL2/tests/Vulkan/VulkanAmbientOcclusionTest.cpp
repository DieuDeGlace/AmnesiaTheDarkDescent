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

//Ambient occlusion test: renders the occlusion of a hall, and compares look and time with the original shaders of the game.
//Usage: VulkanAmbientOcclusionTest [game folder] [image folder]. Without the game it is only compared with itself.
//Offscreen, no window. Exit code 0 = pass.

#include "LightingTestScene.h"

#include "graphics/AmbientOcclusion.h"
#include "graphics/Bitmap.h"
#include "graphics/GpuProgram.h"
#include "graphics/GpuShader.h"
#include "graphics/TextureCreator.h"
#include "system/LowLevelSystem.h"
#include "system/Platform.h"
#include "system/PreprocessParser.h"
#include "system/String.h"

int hplMain(const tString &asCommandLine){ return 0;}

static int glFailures = 0;

static void Check(bool abX, const char *asWhat)
{
	printf("%s %s\n", abX ? "PASS" : "FAIL", asWhat);
	if(abX==false) ++glFailures;
}

static const int glWidth = 1280;
static const int glHeight = 720;

typedef std::vector<float> tImage;

//////////////////////////////////////////////////////////////////////////
// ORIGINAL SSAO
//////////////////////////////////////////////////////////////////////////

/**
 * The shaders of the game, used the same way as in cRendererDeferred::RenderSSAO. They are only read from the game folder.
 */
class cOriginalSsao
{
public:
	cOriginalSsao(cLowLevelGraphicsVulkan *apGfx, const tString& asGameFolder, int alWidth, int alHeight, int alSamples) : mpGfx(apGfx)
	{
		msFolder = asGameFolder + "/core/shaders/";
		mvFullSize = cVector2f((float)alWidth, (float)alHeight);
		mvSize = cVector2l(alWidth/2, alHeight/2);

		mpDepthTexture = CreateTarget(ePixelFormat_RGB16, &mpDepthBuffer);
		mpOccTexture = CreateTarget(ePixelFormat_RGB, &mpOccBuffer);
		mpBlurTexture = CreateTarget(ePixelFormat_RGB, &mpBlurBuffer);

		mpDisk = mpGfx->CreateTexture("Disk", eTextureType_2D, eTextureUsage_Normal);
		cTextureCreator creator(mpGfx, NULL);
		creator.GenerateScatterDiskMap2D(mpDisk, 4, alSamples, false);

		cParserVarContainer vars;
		vars.Add("Deferred_32bit"); vars.Add("UseUv");
		mpUnpackProgram = CreateProgram("deferred_base_vtx.glsl", "deferred_unpack_depth_frag.glsl", vars);
		vars.Clear();
		vars.Add("BlurHorisontal");
		mpBlurProgram[0] = CreateProgram("deferred_ssao_blur_vtx.glsl", "deferred_ssao_blur_frag.glsl", vars);
		vars.Clear();
		mpBlurProgram[1] = CreateProgram("deferred_ssao_blur_vtx.glsl", "deferred_ssao_blur_frag.glsl", vars);
		vars.Add("SampleNumDiv2", alSamples / 2);
		mpOccProgram = CreateProgram("deferred_ssao_render_vtx.glsl", "deferred_ssao_render_frag.glsl", vars);
	}

	~cOriginalSsao()
	{
		hplDelete(mpDepthBuffer); hplDelete(mpOccBuffer); hplDelete(mpBlurBuffer);
		hplDelete(mpDepthTexture); hplDelete(mpOccTexture); hplDelete(mpBlurTexture); hplDelete(mpDisk);
		hplDelete(mpUnpackProgram); hplDelete(mpBlurProgram[0]); hplDelete(mpBlurProgram[1]); hplDelete(mpOccProgram);
		for(size_t i=0; i<mvShaders.size(); ++i) hplDelete(mvShaders[i]);
	}

	void Render(iFrameBuffer *apColorBuffer, iTexture *apDepth)
	{
		const float fFar = cLightingTestScene::kfFarPlane;
		const cVector2f vSize((float)mvSize.x, (float)mvSize.y);
		mpGfx->SetDepthTestActive(false);
		mpGfx->SetDepthWriteActive(false);
		mpGfx->SetCullActive(false);
		mpGfx->SetBlendActive(false);
		mpGfx->SetMatrix(eMatrix_ModelView, cMatrixf::Identity);
		mpGfx->SetMatrix(eMatrix_Projection, cMath::MatrixTranslate(cVector3f(-1,-1,0)));

		Draw(mpDepthBuffer, mpUnpackProgram, apDepth, NULL, mvFullSize);

		mpOccProgram->SetFloat(mpOccProgram->GetVariableId("afFarPlane"), fFar);
		mpOccProgram->SetFloat(mpOccProgram->GetVariableId("afScatterLengthMul"), 0.2f);
		mpOccProgram->SetVec2f(mpOccProgram->GetVariableId("avScatterLengthLimits"), 0.015f, 0.13f);
		mpOccProgram->SetVec2f(mpOccProgram->GetVariableId("avScreenSize"), vSize.x, vSize.y);
		mpOccProgram->SetFloat(mpOccProgram->GetVariableId("afDepthDiffMul"), 1.5f);
		Draw(mpOccBuffer, mpOccProgram, mpDepthTexture, mpDisk, vSize);

		for(int i=0; i<2; ++i)
		{
			mpBlurProgram[i]->SetFloat(mpBlurProgram[i]->GetVariableId("afFarPlane"), fFar);
			Draw(i==0 ? mpBlurBuffer : mpOccBuffer, mpBlurProgram[i], i==0 ? mpOccTexture : mpBlurTexture, mpDepthTexture, vSize);
		}

		mpGfx->SetBlendActive(true);
		mpGfx->SetBlendFunc(eBlendFunc_Zero, eBlendFunc_SrcColor);
		mpGfx->SetColorWriteActive(true, true, true, false);
		Draw(apColorBuffer, NULL, mpOccTexture, NULL, vSize);
		mpGfx->SetColorWriteActive(true, true, true, true);
		mpGfx->SetBlendActive(false);
		mpGfx->SetTexture(0, NULL);
	}

private:
	void Draw(iFrameBuffer *apBuffer, iGpuProgram *apProgram, iTexture *apTexture0, iTexture *apTexture1, const cVector2f& avUvSize)
	{
		mpGfx->SetCurrentFrameBuffer(apBuffer);
		mpGfx->SetTexture(0, apTexture0);
		mpGfx->SetTexture(1, apTexture1);
		if(apProgram) apProgram->Bind();
		mpGfx->DrawQuad(cVector3f(0,0,0), cVector2f(2,2), cVector2f(0,0), avUvSize);
		if(apProgram) apProgram->UnBind();
		mpGfx->SetTexture(1, NULL);
	}

	iTexture* CreateTarget(ePixelFormat aFormat, iFrameBuffer **apBuffer)
	{
		iTexture *pTexture = mpGfx->CreateTexture("Ssao", eTextureType_Rect, eTextureUsage_RenderTarget);
		pTexture->SetUseMipMaps(false);
		pTexture->CreateFromRawData(cVector3l(mvSize.x, mvSize.y, 1), aFormat, NULL);
		pTexture->SetWrapSTR(eTextureWrap_ClampToEdge);
		*apBuffer = mpGfx->CreateFrameBuffer("Ssao");
		(*apBuffer)->SetTexture2D(0, pTexture);
		(*apBuffer)->CompileAndValidate();
		return pTexture;
	}

	iGpuProgram* CreateProgram(const tString& asVtx, const tString& asFrag, cParserVarContainer& aVars)
	{
		iGpuProgram *pProgram = mpGfx->CreateGpuProgram(asFrag);
		for(int i=0; i<2; ++i)
		{
			const tString& sFile = i==0 ? asVtx : asFrag;
			const eGpuShaderType type = i==0 ? eGpuShaderType_Vertex : eGpuShaderType_Fragment;
			const tWString sPath = cString::To16Char(msFolder + sFile);
			tString sData, sParsed;
			sData.resize(cPlatform::GetFileSize(sPath));
			cPlatform::CopyFileToBuffer(sPath, &sData[0], (unsigned int)sData.size());
			cPreprocessParser parser;
			parser.Parse(&sData, &sParsed, &aVars, cString::To16Char(msFolder));

			iGpuShader *pShader = mpGfx->CreateGpuShader(sFile, type);
			if(pShader->CreateFromString(sParsed.c_str())==false) Check(false, sFile.c_str());
			tParseVarMap *pVars = parser.GetParsingVarContainer()->GetMapPtr();
			for(tParseVarMapIt it = pVars->begin(); i==1 && it != pVars->end(); ++it)
			{
				if(it->first.compare(0, 8, "sampler_") == 0) pShader->AddSamplerUnit(it->first.substr(8), cString::ToInt(it->second.c_str(), 0));
			}
			pProgram->SetShader(type, pShader);
			mvShaders.push_back(pShader);
		}
		pProgram->Link();
		return pProgram;
	}

	cLowLevelGraphicsVulkan *mpGfx;
	tString msFolder;
	cVector2f mvFullSize;
	cVector2l mvSize;
	iTexture *mpDepthTexture, *mpOccTexture, *mpBlurTexture, *mpDisk;
	iFrameBuffer *mpDepthBuffer, *mpOccBuffer, *mpBlurBuffer;
	iGpuProgram *mpUnpackProgram, *mpOccProgram, *mpBlurProgram[2];
	std::vector<iGpuShader*> mvShaders;
};

//////////////////////////////////////////////////////////////////////////
// HELPERS
//////////////////////////////////////////////////////////////////////////

static void Save(const tString& asFolder, const tString& asName, const tImage& avImage)
{
	if(asFolder == "") return;
	FILE *pFile = fopen((asFolder + "/ao_" + asName + ".bmp").c_str(), "wb");
	if(pFile==NULL) return;
	unsigned char vHeader[54] = {'B','M'};
	int vInfo[] = { 54 + glWidth*glHeight*3, 0, 54, 40, glWidth, glHeight, 1 | (24<<16), 0, glWidth*glHeight*3, 0, 0, 0, 0 };
	memcpy(vHeader + 2, vInfo, sizeof(vInfo));
	fwrite(vHeader, 1, 54, pFile);
	for(size_t i=0; i<avImage.size(); ++i)
	{
		unsigned char lValue = (unsigned char)(cMath::Clamp(avImage[i], 0.0f, 1.0f)*255 + 0.5f);
		unsigned char vBGR[3] = { lValue, lValue, lValue };
		fwrite(vBGR, 1, 3, pFile);
	}
	fclose(pFile);
}

static cBitmap* ReadTexture(cLowLevelGraphicsVulkan *apGfx, iTexture *apTexture)
{
	iFrameBuffer *pBuffer = apGfx->CreateFrameBuffer("Read");
	pBuffer->SetTexture2D(0, apTexture);
	pBuffer->CompileAndValidate();
	apGfx->SetCurrentFrameBuffer(pBuffer);
	cBitmap *pBitmap = apGfx->CopyFrameBufferToBitmap();
	apGfx->SetCurrentFrameBuffer(NULL);
	hplDelete(pBuffer);
	return pBitmap;
}

//////////////////////////////////////////////////////////////////////////
// TEST
//////////////////////////////////////////////////////////////////////////

class cRegion
{
public:
	cRegion(const char *asName) : msName(asName), mfNew(0), mfOld(0), mlCount(0) {}
	const char *msName;
	double mfNew, mfOld;
	int mlCount;
};

static void RunTest(cLowLevelGraphicsVulkan *apGfx, const tString& asGameFolder, const tString& asFolder)
{
	cLightingTestScene scene;
	scene.CreateHall();
	//Some boxes on the floor, they are objects otherwise
	for(int i=0; i<12; ++i)
	{
		cVector3f vPos(-7.0f + 2.6f*(i%6), 0, 9.0f - 4.0f*(i/6));
		cLightingTestScene::AddBox(scene.mvStatic, vPos, vPos + cVector3f(0.8f,0.8f,0.8f), 1, cColor(1,1));
	}
	for(size_t i=0; i<scene.mvStatic.size(); ++i) for(int j=0; j<3; ++j) scene.mvStatic[i].mvAlbedo[j] = 1;
	scene.CreateGBuffer(apGfx, glWidth, glHeight);

	cMatrixf mtxProjection = cMatrixf::Identity;
	mtxProjection.m[1][1] = (float)glWidth/glHeight;
	const float fFar = cLightingTestScene::kfFarPlane;

	tImage vDepth(glWidth*glHeight);
	cBitmap *pDepth = ReadTexture(apGfx, scene.mvGBuffer[2]);
	cBitmap *pNormal = ReadTexture(apGfx, scene.mvGBuffer[1]);
	const unsigned char *pDepthData = pDepth->GetData(0,0)->mpData;
	const unsigned char *pNormalData = pNormal->GetData(0,0)->mpData;
	for(size_t i=0; i<vDepth.size(); ++i) vDepth[i] = (pDepthData[i*4] + pDepthData[i*4+1]/255.0f + pDepthData[i*4+2]/65025.0f) / 255.0f * fFar;

	std::vector<unsigned char> vWhite(glWidth*glHeight*4, 255);

	tImage vOriginal;
	if(asGameFolder != "")
	{
		scene.mvGBuffer[0]->SetRawData(0, 0, cVector3l(glWidth,glHeight,1), ePixelFormat_RGBA, &vWhite[0]);
		iFrameBuffer *pColorBuffer = apGfx->CreateFrameBuffer("Color");
		pColorBuffer->SetTexture2D(0, scene.mvGBuffer[0]);
		pColorBuffer->CompileAndValidate();
		{
			cOriginalSsao original(apGfx, asGameFolder, glWidth, glHeight, 8);
			original.Render(pColorBuffer, scene.mvGBuffer[2]);
			cBitmap *pColor = ReadTexture(apGfx, scene.mvGBuffer[0]);
			vOriginal.resize(vDepth.size());
			for(size_t i=0; i<vOriginal.size(); ++i) vOriginal[i] = pColor->GetData(0,0)->mpData[i*4] / 255.0f;
			hplDelete(pColor);
			apGfx->SwapBuffers();
		}
		hplDelete(pColorBuffer);
		Save(asFolder, "original", vOriginal);
	}
	tImage vBest;
	for(int lDiv=1; lDiv<=2; ++lDiv)
	for(int lSamples=32; lSamples>=4; lSamples/=2)
	{
		scene.mvGBuffer[0]->SetRawData(0, 0, cVector3l(glWidth,glHeight,1), ePixelFormat_RGBA, &vWhite[0]);

		cAmbientOcclusionSettings settings;
		settings.mlSamples = lSamples;
		settings.mlSizeDiv = lDiv;
		apGfx->GetAmbientOcclusion()->Render(settings, mtxProjection, fFar, cVector2l(glWidth,glHeight), scene.mvGBuffer[0], scene.mvGBuffer[1], scene.mvGBuffer[2]);

		cBitmap *pColor = ReadTexture(apGfx, scene.mvGBuffer[0]);
		const unsigned char *pColorData = pColor->GetData(0,0)->mpData;
		tImage vNew(vDepth.size());
		bool bAlphaKept = true;
		for(size_t i=0; i<vNew.size(); ++i)
		{
			vNew[i] = pColorData[i*4] / 255.0f;
			if(pColorData[i*4+3] != 255) bAlphaKept = false;
		}
		hplDelete(pColor);
		tString sName = cString::ToString(lSamples) + (lDiv==1 ? "_full" : "_half");
		Save(asFolder, sName, vNew);
		apGfx->SwapBuffers();

		////////////////////////////
		// Noise is the difference to the pixels next to it on open surfaces, quality is the difference to the best setting
		if(vBest.empty()) vBest = vNew;
		double fNoise=0, fError=0;
		int lNoiseCount=0;
		for(int y=1; y<glHeight-1; ++y) for(int x=1; x<glWidth-1; ++x)
		{
			int i = y*glWidth+x;
			fError += fabsf(vNew[i] - vBest[i]);
			if(vBest[i] < 0.97f) continue;
			fNoise += fabsf(vNew[i] - vNew[i+1]) + fabsf(vNew[i] - vNew[i+glWidth]);
			lNoiseCount += 2;
		}
		fNoise /= cMath::Max(lNoiseCount, 1);
		fError /= vNew.size();
		printf("\n%s samples: noise %.4f, difference to best %.4f\n", sName.c_str(), fNoise, fError);
		Check(bAlphaKept, "alpha is not changed");
		Check(fNoise < 0.004, "smooth on open surfaces");
		Check(fError < 0.04, "same look with all settings");

		if(lSamples != 8 || lDiv != 2 || vOriginal.empty()) continue;

		////////////////////////////
		// Default setting compared with the original
		cRegion vRegions[] = { "floor < 5 m", "floor 5-12 m", "floor > 12 m", "walls and pillars", "ceiling", "all" };
		for(int y=0; y<glHeight; ++y) for(int x=0; x<glWidth; ++x)
		{
			int i = y*glWidth+x;
			int lRegion = 3;
			if(pNormalData[i*4+1] > 200) lRegion = vDepth[i] < 5 ? 0 : (vDepth[i] < 12 ? 1 : 2);
			else if(pNormalData[i*4+1] < 50) lRegion = 4;
			cRegion *pRegions[] = { &vRegions[lRegion], &vRegions[5] };
			for(int j=0; j<2; ++j)
			{
				pRegions[j]->mfNew += vNew[i];
				pRegions[j]->mfOld += vOriginal[i];
				pRegions[j]->mlCount++;
			}
		}
		for(int i=0; i<6; ++i)
		{
			if(vRegions[i].mlCount==0) continue;
			Check(fabs(vRegions[i].mfNew - vRegions[i].mfOld) < vRegions[i].mlCount * 0.06, "as dark as the original");
			printf("     %-20s new %.3f, original %.3f\n", vRegions[i].msName, vRegions[i].mfNew/vRegions[i].mlCount, vRegions[i].mfOld/vRegions[i].mlCount);
		}
	}

	hplDelete(pDepth);
	hplDelete(pNormal);
	scene.Destroy(apGfx);
}

//----------------------------------------------------

/**
 * Whole frames at 1080p with nothing but the occlusion in them
 */
static void RunBenchmark(cLowLevelGraphicsVulkan *apGfx, const tString& asGameFolder)
{
	cLightingTestScene scene;
	scene.CreateHall();
	scene.CreateGBuffer(apGfx, 1920, 1080);
	cMatrixf mtxProjection = cMatrixf::Identity;
	mtxProjection.m[1][1] = 1920.0f/1080.0f;

	iFrameBuffer *pColorBuffer = apGfx->CreateFrameBuffer("Color");
	pColorBuffer->SetTexture2D(0, scene.mvGBuffer[0]);
	pColorBuffer->CompileAndValidate();

	//The time of an empty frame is taken off
	float fEmpty = 0;
	printf("\n");
	for(int lType=0; lType<3; ++lType)
	for(int lSamples=4; lSamples<=32; lSamples*=2)
	{
		if(lType==0 && (asGameFolder=="" || lSamples==32)) continue;	//The original can only be made with up to 16 samples here

		cAmbientOcclusionSettings settings;
		settings.mlSamples = lSamples;
		settings.mlSizeDiv = lType==2 ? 1 : 2;
		cOriginalSsao *pOriginal = lType==0 ? hplNew(cOriginalSsao, (apGfx, asGameFolder, 1920, 1080, lSamples)) : NULL;
		for(int lEmpty = fEmpty==0 ? 1 : 0; lEmpty>=0; --lEmpty)
		{
			const int lFrames = 500;
			unsigned long lStart = 0;
			for(int i=0; i<lFrames+20; ++i)
			{
				if(i==20){ apGfx->GetDevice()->WaitIdle(); lStart = cPlatform::GetApplicationTime();}
				apGfx->GetCommandBuffer();
				if(lEmpty==0 && pOriginal) pOriginal->Render(pColorBuffer, scene.mvGBuffer[2]);
				if(lEmpty==0 && pOriginal==NULL)
				{
					apGfx->GetAmbientOcclusion()->Render(	settings, mtxProjection, cLightingTestScene::kfFarPlane, cVector2l(1920,1080),
															scene.mvGBuffer[0], scene.mvGBuffer[1], scene.mvGBuffer[2]);
				}
				apGfx->SetCurrentFrameBuffer(NULL);
				apGfx->SwapBuffers();
			}
			apGfx->GetDevice()->WaitIdle();
			float fTime = (float)(cPlatform::GetApplicationTime() - lStart) / lFrames;
			if(lEmpty) fEmpty = fTime;
			else printf("1080p, %s, %2d samples: %.2f ms\n", lType==0 ? "original half resolution" : (lType==1 ? "new half resolution" : "new full resolution"), lSamples, fTime - fEmpty);
		}
		if(pOriginal) hplDelete(pOriginal);
	}
	hplDelete(pColorBuffer);
	scene.Destroy(apGfx);
}

//----------------------------------------------------

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_ambient_occlusion_test.log"));

	for(int i=0; i<2; ++i)
	{
		const bool bValidation = i==0;
		cLowLevelGraphicsVulkan *pGfx = hplNew(cLowLevelGraphicsVulkan, ());
		if(pGfx->InitOffscreen(64, 64, bValidation)==false || pGfx->GetAmbientOcclusion()==NULL)
		{
			printf("FAIL init\n");
			return 1;
		}

		if(bValidation)
		{
			RunTest(pGfx, argc > 1 ? argv[1] : "", argc > 2 ? argv[2] : "");
			int lValidationErrors = pGfx->GetDevice()->GetValidationErrorCount();
			printf("\nValidation errors: %d\n", lValidationErrors);
			Check(lValidationErrors==0, "no validation errors");
		}
		else RunBenchmark(pGfx, argc > 1 ? argv[1] : "");
		hplDelete(pGfx);
	}

	if(glFailures==0)	printf("ALL PASSED\n");
	else				printf("%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
