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

//Lighting test: renders a small room through the lighting layer the same way the game does, and checks the light on
//the screen. Runs with ray tracing hardware (if there is any) and in software.
//Offscreen, no window. Run with no arguments, or with a folder to save the images to. Exit code 0 = pass.
//The second argument picks the parts to run, separated by commas, so that they can run at the same time:
//common, basic_hw, basic_sw, physical_hw, physical_sw, compare. All are run without it.

#include "LightingTestScene.h"

#include "system/LowLevelSystem.h"
#include "system/Platform.h"
#include "system/String.h"
#include "graphics/Bitmap.h"

#include <cstdlib>

int hplMain(const tString &asCommandLine){ return 0;}

static int glFailures = 0;

static tString gsParts;

static bool RunPart(const tString& asName)
{
	return gsParts == "" || ("," + gsParts + ",").find("," + asName + ",") != tString::npos;
}

static void Check(bool abX, const char *asWhat)
{
	printf("%s %s\n", abX ? "PASS" : "FAIL", asWhat);
	if(abX==false) ++glFailures;
}

//////////////////////////////////////////////////////////////////////////
// ROOM
//////////////////////////////////////////////////////////////////////////

static const int glSize = 256;

/**
 * Widths must be a multiple of 4
 */
static void SavePicture(const tString& asFile, const std::vector<unsigned char>& avPixels, int alWidth, int alHeight)
{
	FILE *pFile = fopen(asFile.c_str(), "wb");
	if(pFile==NULL) return;
	unsigned char vHeader[54] = {'B','M'};
	int vInfo[] = { 54 + alWidth*alHeight*3, 0, 54, 40, alWidth, alHeight, 1 | (24<<16), 0, alWidth*alHeight*3, 0, 0, 0, 0 };
	memcpy(vHeader + 2, vInfo, sizeof(vInfo));
	fwrite(vHeader, 1, 54, pFile);
	for(int i=0; i<alWidth*alHeight; ++i)
	{
		unsigned char vBGR[3] = { avPixels[i*4+2], avPixels[i*4+1], avPixels[i*4] };
		fwrite(vBGR, 1, 3, pFile);
	}
	fclose(pFile);
}

/**
 * 10x4x10 meter room with a red wall to the left and a blue to the right. Only the room is in the G-buffer.
 */
class cTestRoom
{
public:
	cTestRoom(cLowLevelGraphicsVulkan *apGfx) : mpGfx(apGfx), mpLighting(apGfx->GetLighting()), mlFrameNum(0)
	{
		const cColor grey(0.6f, 1);
		std::vector<cLightingTriangle>& vTris = mScene.mvStatic;
		cLightingTestScene::AddPatch(vTris, cVector3f(-5,0,-5), cVector3f(0,0,10), cVector3f(10,0,0), 4, 4, grey);
		cLightingTestScene::AddPatch(vTris, cVector3f(-5,4,-5), cVector3f(10,0,0), cVector3f(0,0,10), 4, 4, grey);
		cLightingTestScene::AddPatch(vTris, cVector3f(-5,0,-5), cVector3f(0,4,0), cVector3f(0,0,10), 4, 4, cColor(0.8f,0.05f,0.05f,1));
		cLightingTestScene::AddPatch(vTris, cVector3f(5,0,-5), cVector3f(0,0,10), cVector3f(0,4,0), 4, 4, cColor(0.05f,0.05f,0.8f,1));
		cLightingTestScene::AddPatch(vTris, cVector3f(-5,0,-5), cVector3f(10,0,0), cVector3f(0,4,0), 4, 4, grey);
		cLightingTestScene::AddPatch(vTris, cVector3f(-5,0,5), cVector3f(0,4,0), cVector3f(10,0,0), 4, 4, grey);
		mScene.mvCamera = cVector3f(0, 2, 4);
		mScene.CreateGBuffer(apGfx, glSize, glSize);

		//Unit cube with shared corners
		for(int i=0; i<8; ++i)
		{
			cVector3f vCorner((i&1) ? 0.5f : -0.5f, (i&2) ? 0.5f : -0.5f, (i&4) ? 0.5f : -0.5f);
			mvCube.insert(mvCube.end(), vCorner.v, vCorner.v + 3);
		}
		const unsigned int vIndices[36] = {	0,2,1, 1,2,3, 4,5,6, 5,7,6, 0,1,4, 1,5,4, 2,6,3, 3,6,7, 0,4,2, 2,4,6, 1,3,5, 3,7,5 };
		mvCubeIndices.assign(vIndices, vIndices + 36);
	}

	~cTestRoom(){ mScene.Destroy(mpGfx);}

	void SetSettings(const cLightingSettings& aSettings)
	{
		mpLighting->SetSettings(aSettings);
		mpLighting->SetStaticGeometry(&mScene.mvStatic[0], (int)mScene.mvStatic.size());
	}

	static cLightingLight GetLight(const cVector3f& avPos, float afShadowStrength)
	{
		cLightingLight light;
		memset(&light, 0, sizeof(light));
		memcpy(light.mvPositionRadius, avPos.v, sizeof(float)*3);
		light.mvPositionRadius[3] = 8;
		light.mvDiffuse[0] = light.mvDiffuse[1] = light.mvDiffuse[2] = 0.9f;
		light.mvParams[0] = 0.15f;
		light.mvParams[2] = afShadowStrength;
		memcpy(light.mvShadowSource, avPos.v, sizeof(float)*3);
		light.mvShadowSource[3] = 0.15f;
		return light;
	}

	void AddCube(const cVector3f& avPos, const cVector3f& avScale, bool abCastShadows, unsigned int alVersion=0)
	{
		cLightingMesh mesh;
		memset(&mesh, 0, sizeof(mesh));
		mesh.mlId = 7;
		mesh.mlVersion = alVersion;
		mesh.mpPositions = &mvCube[0];
		mesh.mlPositionStride = 3;
		mesh.mlVertexNum = 8;
		mesh.mpIndices = &mvCubeIndices[0];
		mesh.mlIndexNum = 36;
		mesh.mvAlbedo[0] = mesh.mvAlbedo[1] = mesh.mvAlbedo[2] = 0.5f;
		mpLighting->AddObject(mesh, cMath::MatrixMul(cMath::MatrixTranslate(avPos), cMath::MatrixScale(avScale)), abCastShadows);
	}

	void Begin()
	{
		mpGfx->GetCommandBuffer();
		mpLighting->BeginFrame();
	}

	/**
	 * Renders to an accumulation buffer with the specified grey level in it.
	 */
	void End(float afBackground=0)
	{
		mpGfx->SetCurrentFrameBuffer(mScene.mpAccumBuffer);
		mpGfx->SetClearColor(cColor(afBackground, 1));
		mpGfx->ClearFrameBuffer(eClearFrameBufferFlag_Color);

		cLightingFrame frame;
		mScene.GetFrame(&frame);
		iTexture *vGBuffer[4] = { mScene.mvGBuffer[0], mScene.mvGBuffer[1], mScene.mvGBuffer[2], NULL };
		mpLighting->RenderFrame(frame, vGBuffer, mScene.mpFalloff, mScene.mpAccumBuffer);
	}

	void Read(const tString& asName)
	{
		cBitmap *pBitmap = mScene.CreateBitmap(mpGfx);
		mvPixels.assign(pBitmap->GetData(0,0)->mpData, pBitmap->GetData(0,0)->mpData + glSize*glSize*4);
		hplDelete(pBitmap);
		if(msFolder != "") SavePicture(msFolder + "/" + msPrefix + asName + ".bmp", mvPixels, glSize, glSize);
	}

	void Swap()
	{
		mpGfx->SetCurrentFrameBuffer(NULL);
		mpGfx->SwapBuffers();
		++mlFrameNum;
	}

	/**
	 * Average color around a place in the room, 0-255
	 */
	cVector3f GetColor(const cVector3f& avPos, int alSize=2)
	{
		cVector3f vView = avPos - mScene.mvCamera;
		int lX = (int)((vView.x / -vView.z * 0.5f + 0.5f) * glSize);
		int lY = (int)((vView.y / -vView.z * 0.5f + 0.5f) * glSize);
		cVector3f vSum(0);
		for(int y=lY-alSize; y<=lY+alSize; ++y)
		for(int x=lX-alSize; x<=lX+alSize; ++x)
		{
			const unsigned char *pPixel = &mvPixels[(y*glSize + x)*4];
			vSum += cVector3f(pPixel[0], pPixel[1], pPixel[2]);
		}
		return vSum / (float)((alSize*2+1)*(alSize*2+1));
	}

	float GetAverage()
	{
		double fSum = 0;
		for(size_t i=0; i<mvPixels.size(); ++i) if(i%4 != 3) fSum += mvPixels[i];
		return (float)(fSum / (glSize*glSize*3));
	}

	cLowLevelGraphicsVulkan *mpGfx;
	iLighting *mpLighting;
	cLightingTestScene mScene;
	std::vector<float> mvCube;
	std::vector<unsigned int> mvCubeIndices;
	std::vector<unsigned char> mvPixels;
	tString msFolder;
	tString msPrefix;
	int mlFrameNum;
};

//////////////////////////////////////////////////////////////////////////
// TESTS
//////////////////////////////////////////////////////////////////////////

static const cVector3f gvLightPos(0, 3.2f, -1);
static const cVector3f gvFloorUnderLight(0, 0, -1);
static const cVector3f gvFloorToTheSide(2.2f, 0, -1);

static cLightingSettings GetSettings(bool abSoftware, eShadowMapQuality aShadowQuality, eShadowMapResolution aShadowResolution)
{
	cLightingSettings settings;
	settings.mbSoftwareRays = abSoftware;
	settings.mShadowQuality = aShadowQuality;
	settings.mShadowResolution = aShadowResolution;
	settings.mbPhysicalLight = false;	//Has tests of its own
	return settings;
}

//----------------------------------------------------

static void TestDark(cTestRoom& aRoom)
{
	for(int i=0; i<4; ++i)
	{
		aRoom.Begin();
		aRoom.End(40/255.0f);
		if(i==3) aRoom.Read("dark");
		aRoom.Swap();
	}
	bool bSame = true;
	for(size_t i=0; i<aRoom.mvPixels.size(); ++i) if(i%4 != 3 && aRoom.mvPixels[i] != 40) bSame = false;
	Check(bSame, "nothing is added when there are no lights");
}

//----------------------------------------------------

static void TestShadows(cTestRoom& aRoom)
{
	////////////////////////////
	// Open floor, compared with the light calculated here
	const cLightingLight light = cTestRoom::GetLight(gvLightPos, 1);
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(light);
	aRoom.End();
	aRoom.Read("open");
	aRoom.Swap();
	cVector3f vOpen = aRoom.GetColor(gvFloorUnderLight);
	float fExpected = 0.6f * 0.9f * (1.0f - (3.2f*3.2f)/(8*8)) * 255;
	printf("     floor is %.1f, direct light alone is %.1f\n", vOpen.x, fExpected);
	Check(vOpen.x > fExpected - 2 && vOpen.x < fExpected * 1.4f, "brightness of the direct light");

	////////////////////////////
	// A cube between the light and the floor
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(light);
	aRoom.AddCube(cVector3f(0,1.5f,-1), 1, true);
	aRoom.End();
	aRoom.Read("cube");
	aRoom.Swap();
	cVector3f vShadow = aRoom.GetColor(gvFloorUnderLight);
	cVector3f vSide = aRoom.GetColor(gvFloorToTheSide);
	printf("     under the cube %.1f, beside it %.1f\n", vShadow.x, vSide.x);
	Check(vShadow.x < vOpen.x * 0.35f, "cube casts a shadow");
	Check(vSide.x > vShadow.x * 2, "no shadow beside it");

	////////////////////////////
	// The same mesh somewhere else
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(light);
	aRoom.AddCube(cVector3f(1.1f,1.6f,-1), 1, true);
	aRoom.End();
	aRoom.Read("moved");
	aRoom.Swap();
	Check(aRoom.GetColor(gvFloorUnderLight).x > vOpen.x * 0.8f && aRoom.GetColor(gvFloorToTheSide).x < vSide.x * 0.5f, "shadow follows the object in the same frame");

	////////////////////////////
	// Objects that do not cast shadows
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(light);
	aRoom.AddCube(cVector3f(0,1.5f,-1), 1, false);
	aRoom.End();
	aRoom.Read("nocast");
	aRoom.Swap();
	Check(aRoom.GetColor(gvFloorUnderLight).x > vOpen.x * 0.8f, "object without shadows does not cast any");

	////////////////////////////
	// Strength, used to fade out shadows
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(cTestRoom::GetLight(gvLightPos, 0.5f));
	aRoom.AddCube(cVector3f(0,1.5f,-1), 1, true);
	aRoom.End();
	aRoom.Read("half");
	aRoom.Swap();
	float fHalf = aRoom.GetColor(gvFloorUnderLight).x;
	Check(fHalf > vShadow.x + 20 && fHalf < vOpen.x - 20, "shadow with half strength");

	////////////////////////////
	// Lamp right around the light
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(light);
	aRoom.AddCube(gvLightPos, 0.14f, true);
	aRoom.End();
	aRoom.Read("lamp");
	aRoom.Swap();
	Check(aRoom.GetColor(gvFloorUnderLight).x > vOpen.x * 0.8f, "a lamp does not block its own light");

	////////////////////////////
	// Shadows from a flame that is beside the light. The light itself stays where it is.
	cLightingLight flameLight = light;
	flameLight.mvShadowSource[0] -= 2.5f;
	const cVector3f vFlameShadow(1.9f, 0, -1);
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(light);
	aRoom.End();
	aRoom.Read("flame_before");
	aRoom.Swap();
	const float fBefore = aRoom.GetColor(gvFloorUnderLight).x;

	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(flameLight);
	aRoom.End();
	aRoom.Read("flame_open");
	aRoom.Swap();
	cVector3f vFlameOpen = aRoom.GetColor(vFlameShadow);
	const float fWithFlame = aRoom.GetColor(gvFloorUnderLight).x;
	printf("     floor is %.1f, with a flame beside the light %.1f\n", fBefore, fWithFlame);
	Check(fabsf(fWithFlame - fBefore) < 3, "brightness does not depend on the flame");

	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(flameLight);
	aRoom.AddCube(cVector3f(0,1.5f,-1), 1, true);
	aRoom.End();
	aRoom.Read("flame");
	aRoom.Swap();
	Check(aRoom.GetColor(gvFloorUnderLight).x > vOpen.x * 0.8f && aRoom.GetColor(vFlameShadow).x < vFlameOpen.x * 0.5f, "shadow points away from the flame");

	////////////////////////////
	// Chandelier, the flames around the cube light up the floor below it
	cLightingLight ringLight = light;
	ringLight.mvParams[3] = 3.0f;
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(ringLight);
	aRoom.AddCube(cVector3f(0,1.5f,-1), 1, true);
	aRoom.End();
	aRoom.Read("ring");
	aRoom.Swap();
	Check(aRoom.GetColor(gvFloorUnderLight).x > vOpen.x * 0.8f, "light from a ring of flames gets around a cube");

	////////////////////////////
	// Lamp that is larger than the normal clearance
	cLightingLight lampLight = light;
	lampLight.mvShadowSource[3] = 0.35f;
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(lampLight);
	aRoom.AddCube(gvLightPos, 0.34f, true);
	aRoom.End();
	aRoom.Read("large_lamp");
	aRoom.Swap();
	Check(aRoom.GetColor(gvFloorUnderLight).x > vOpen.x * 0.8f, "a large lamp does not block its own light");
}

//----------------------------------------------------

static void TestAnimation(cTestRoom& aRoom, bool abSoftware)
{
	//The vertices move out to the side and back, the matrix is the same all the time. More frames than there are refits in a row.
	const cLightingLight light = cTestRoom::GetLight(gvLightPos, 1);
	std::vector<float> vOriginal = aRoom.mvCube;
	bool bOk = true;
	for(int i=1; i<=150; ++i)
	{
		const bool bAside = (i/5) % 2 == 1;
		for(size_t v=0; v<vOriginal.size(); v+=3) aRoom.mvCube[v] = vOriginal[v] + (bAside ? 3.5f : 0.0f);

		aRoom.Begin();
		aRoom.mpLighting->AddShadowLight(light);
		aRoom.AddCube(cVector3f(0,1.5f,-1), 1, true, i);
		aRoom.End();
		if(i % 5 == 0)
		{
			aRoom.Read("animation");
			bool bShadow = aRoom.GetColor(gvFloorUnderLight).x < 60;
			//Animated objects are not used at all in software
			if(bShadow != (abSoftware ? false : bAside==false)) bOk = false;
		}
		aRoom.Swap();
	}
	aRoom.mvCube = vOriginal;
	Check(bOk, "shadow of an animated mesh");
}

//----------------------------------------------------

static void TestSoftEdges(cTestRoom& aRoom, bool abSoftware)
{
	for(int lQuality=0; lQuality<eShadowMapQuality_LastEnum; ++lQuality)
	for(int lResolution=0; lResolution<eShadowMapResolution_LastEnum; ++lResolution)
	{
		aRoom.SetSettings(GetSettings(abSoftware, (eShadowMapQuality)lQuality, (eShadowMapResolution)lResolution));
		aRoom.Begin();
		aRoom.mpLighting->AddShadowLight(cTestRoom::GetLight(gvLightPos, 1));
		aRoom.AddCube(cVector3f(0,1.5f,-1), 1, true);
		aRoom.End();
		aRoom.Read("soft" + cString::ToString(lQuality) + cString::ToString(lResolution));
		aRoom.Swap();

		//Along the floor from the middle of the shadow and out
		int lBetween = 0;
		for(float fX=0; fX<2.2f; fX+=0.04f)
		{
			float fLight = aRoom.GetColor(cVector3f(fX, 0, -1), 0).x;
			if(fLight > 55 && fLight < 85) ++lBetween;
		}
		printf("     shadow quality %d, resolution %d: %d steps in the edge\n", lQuality, lResolution, lBetween);
		char sText[128];
		sprintf(sText, "shadow edge with quality %d and resolution %d", lQuality, lResolution);
		//The edge is 3 to 4 pixels wide here. Less resolution makes it softer, also for hard shadows.
		Check(lQuality > 0 ? lBetween >= 2 : (lResolution < 2 || lBetween <= 1), sText);
	}

	////////////////////////////
	// Hard shadows do not use the ring of flames, the middle of the lamp must not block the light then
	cLightingLight ringLight = cTestRoom::GetLight(gvLightPos, 1);
	ringLight.mvParams[3] = 1.0f;
	aRoom.SetSettings(GetSettings(abSoftware, eShadowMapQuality_Low, eShadowMapResolution_High));
	aRoom.Begin();
	aRoom.mpLighting->AddShadowLight(ringLight);
	aRoom.AddCube(gvLightPos, 0.8f, true);
	aRoom.End();
	aRoom.Read("ring_low");
	aRoom.Swap();
	Check(aRoom.GetColor(gvFloorUnderLight).x > 85, "a ring of flames with hard shadows");
}

//----------------------------------------------------

static void TestIndirect(cTestRoom& aRoom, bool abSoftware)
{
	////////////////////////////
	// A light that the normal renderer draws, so all that is added is indirect light. It shines on the red wall.
	aRoom.SetSettings(GetSettings(abSoftware, eShadowMapQuality_Medium, eShadowMapResolution_Medium));
	cLightingLight light = cTestRoom::GetLight(cVector3f(-3,2,-1), 0);
	float fMin = 1000, fMax = 0;
	for(int i=0; i<200; ++i)
	{
		aRoom.Begin();
		aRoom.mpLighting->AddLight(light);
		aRoom.End();
		if(i >= 100 && i % 10 == 0)
		{
			aRoom.Read("indirect");
			fMin = cMath::Min(fMin, aRoom.GetAverage());
			fMax = cMath::Max(fMax, aRoom.GetAverage());
		}
		aRoom.Swap();
	}
	cVector3f vLeft = aRoom.GetColor(cVector3f(-3.5f,0,-1), 4);
	printf("     floor at the red wall %.1f %.1f %.1f, average %.2f to %.2f\n", vLeft.x, vLeft.y, vLeft.z, fMin, fMax);
	Check(vLeft.x > 3 && vLeft.x > vLeft.z * 1.5f, "red wall colors the floor");
	Check(fMax - fMin < 0.05f * fMax + 0.1f, "indirect light is stable");

	////////////////////////////
	// The grid wraps around in memory. After a walk through the room all is as before.
	const float fBefore = aRoom.GetAverage();
	const std::vector<unsigned char> vBefore = aRoom.mvPixels;
	const cVector3f vCamera = aRoom.mScene.mvCamera;
	for(int i=0; i<400; ++i)
	{
		aRoom.mScene.mvCamera = vCamera + cVector3f(sinf(i*kPif/200)*40, sinf(i*kPif/100)*9, sinf(i*kPif/200)*-25);
		if(i==399) aRoom.mScene.mvCamera = vCamera;
		aRoom.Begin();
		aRoom.mpLighting->AddLight(light);
		aRoom.End();
		if(i==399) aRoom.Read("indirect_after_walk");
		aRoom.Swap();
	}
	int lDifferent = 0;
	for(size_t i=0; i<vBefore.size(); ++i) if(abs((int)vBefore[i] - (int)aRoom.mvPixels[i]) > 10) ++lDifferent;
	printf("     average before %.2f and after %.2f, %d pixels are different\n", fBefore, aRoom.GetAverage(), lDifferent / 3);
	Check(fabsf(aRoom.GetAverage() - fBefore) < fBefore * 0.12f && lDifferent < glSize*glSize/100, "indirect light after the grid has moved");

	////////////////////////////
	// Light turned off
	for(int i=0; i<240; ++i)
	{
		aRoom.Begin();
		aRoom.End();
		if(i==239) aRoom.Read("indirect_off");
		aRoom.Swap();
	}
	Check(aRoom.GetAverage() < 0.05f, "indirect light goes away with the light");

	////////////////////////////
	// A light on the other side of the wall
	for(int i=0; i<60; ++i)
	{
		aRoom.Begin();
		aRoom.mpLighting->AddLight(cTestRoom::GetLight(cVector3f(-6.5f,2,-1), 0));
		aRoom.End();
		if(i==59) aRoom.Read("indirect_outside");
		aRoom.Swap();
	}
	printf("     average with a light outside of the room %.2f\n", aRoom.GetAverage());
	Check(aRoom.GetAverage() < 0.3f, "indirect light does not go through walls");
}

//----------------------------------------------------

static void TestQuality(cTestRoom& aRoom, bool abSoftware)
{
	float vAverage[eLightingQuality_LastEnum] = {0};
	for(int lQuality=0; lQuality<eLightingQuality_LastEnum; ++lQuality)
	{
		cLightingSettings settings;
		settings.mbSoftwareRays = abSoftware;
		settings.mQuality = (eLightingQuality)lQuality;
		settings.mbPhysicalLight = false;
		aRoom.SetSettings(settings);
		if(lQuality==eLightingQuality_Off) Check(aRoom.mpLighting->IsActive()==false && aRoom.mpLighting->GetMaxShadowLights()==0, "lighting can be turned off");
		for(int i=0; i<100; ++i)
		{
			aRoom.Begin();
			aRoom.mpLighting->AddLight(cTestRoom::GetLight(gvLightPos, 0));
			aRoom.End();
			if(i==99) aRoom.Read("quality" + cString::ToString(lQuality));
			aRoom.Swap();
		}
		vAverage[lQuality] = aRoom.GetAverage();
	}
	printf("     average light: off %.2f, low %.2f, medium %.2f, high %.2f\n", vAverage[0], vAverage[1], vAverage[2], vAverage[3]);
	Check(vAverage[0]==0 && vAverage[2] > 1, "light is only added when turned on");
	//The grid of the lowest level does not reach the end of the room
	Check(fabsf(vAverage[1]-vAverage[3]) < vAverage[3]*0.35f && fabsf(vAverage[2]-vAverage[3]) < vAverage[3]*0.2f, "all quality levels give about the same light");

	cLightingSettings settings;
	settings.mbSoftwareRays = abSoftware;
	settings.mbShadows = false;
	aRoom.mpLighting->SetSettings(settings);
	Check(aRoom.mpLighting->IsActive() && aRoom.mpLighting->GetMaxShadowLights()==0, "shadows can be turned off");
}

//----------------------------------------------------

static cLightingLight GetFlame(const cVector3f& avPos, float afShadowStrength, const cColor& aColor)
{
	cLightingLight light = cTestRoom::GetLight(avPos, afShadowStrength);
	light.mvPositionRadius[3] = 10;
	light.mvParams[0] = 0.05f;
	light.mvParams[1] = (float)eLightingLightType_Flame;
	light.mvDiffuse[0] = aColor.r; light.mvDiffuse[1] = aColor.g; light.mvDiffuse[2] = aColor.b; light.mvDiffuse[3] = 0.8f;
	return light;
}

static void TestPhysicalLight(cTestRoom& aRoom, bool abSoftware)
{
	cLightingSettings settings = GetSettings(abSoftware, eShadowMapQuality_Medium, eShadowMapResolution_High);
	settings.mbPhysicalLight = true;
	aRoom.SetSettings(settings);
	TestDark(aRoom);

	////////////////////////////
	// Compared with the light calculated here, on top of something that already is in the picture
	const float fBackground = 0.3f;
	aRoom.Begin();
	aRoom.mpLighting->AddDirectLight(GetFlame(gvLightPos, 0, cColor(3, 1)));
	aRoom.End(fBackground);
	aRoom.Read("flame_direct");
	aRoom.Swap();
	const float fEdge = 1.0f - powf(3.2f/10, 4);
	const float fLinear = powf(0.6f, 2.2f) * 3 * fEdge*fEdge / (3.2f*3.2f + 0.01f);
	const float fExpected = powf(powf(fBackground, 2.2f) + fLinear, 1/2.2f) * 255;
	const float fDirect = aRoom.GetColor(gvFloorUnderLight).x;
	printf("     floor below a flame is %.1f, direct light alone is %.1f\n", fDirect, fExpected);
	Check(fDirect > fExpected - 2 && fDirect < fExpected * 1.25f, "brightness of a flame");

	////////////////////////////
	// The last of 16 lights has a shadow like the first
	for(int lUsed=0; lUsed<16; lUsed+=5)
	{
		aRoom.Begin();
		for(int i=0; i<16; ++i) aRoom.mpLighting->AddShadowLight(GetFlame(gvLightPos, 1, i==lUsed ? cColor(3, 1) : cColor(0, 1)));
		aRoom.AddCube(cVector3f(0,1.5f,-1), 1, true);
		aRoom.End();
		aRoom.Read("flame_shadow");
		aRoom.Swap();
		printf("     under the cube %.1f, beside it %.1f\n", aRoom.GetColor(gvFloorUnderLight).x, aRoom.GetColor(gvFloorToTheSide).x);
		Check(aRoom.GetColor(gvFloorUnderLight).x < fDirect * 0.4f && aRoom.GetColor(gvFloorToTheSide).x > fDirect * 0.4f, "shadow of one of 16 lights");
	}
}

//----------------------------------------------------

static void AddSegment(std::vector<cLightingTriangle>& avTris, const cVector3f& avCentre, const cVector3f& avX, const cVector3f& avY, const cVector3f& avZ, const cColor& aColor)
{
	const cVector3f vMin = avCentre - (avX + avY + avZ)*0.5f;
	cLightingTestScene::AddPatch(avTris, vMin, avZ, avY, 1, 1, aColor);
	cLightingTestScene::AddPatch(avTris, vMin+avX, avY, avZ, 1, 1, aColor);
	cLightingTestScene::AddPatch(avTris, vMin, avX, avZ, 1, 1, aColor);
	cLightingTestScene::AddPatch(avTris, vMin+avY, avZ, avX, 1, 1, aColor);
	cLightingTestScene::AddPatch(avTris, vMin, avY, avX, 1, 1, aColor);
	cLightingTestScene::AddPatch(avTris, vMin+avZ, avX, avY, 1, 1, aColor);
}

/**
 * A room with a chandelier the size of chandelier_simple and a candle at the wall, with the lights the renderer makes for them
 */
static void TestChandelier(cLowLevelGraphicsVulkan *apGfx, const tString& asFolder)
{
	const cColor stone(0.42f, 0.36f, 0.3f, 1), wood(0.36f, 0.24f, 0.15f, 1), iron(0.3f, 0.28f, 0.26f, 1), wax(0.8f, 0.75f, 0.6f, 1);
	const cVector3f vCentre(0, 2.6f, -1);
	const cVector3f vCandle(-3.7f, 1.7f, -2.5f);
	const float fRing = 0.51f;

	cLightingTestScene scene;
	std::vector<cLightingTriangle>& vTris = scene.mvStatic;
	cLightingTestScene::AddPatch(vTris, cVector3f(-4,0,-5), cVector3f(0,0,10), cVector3f(8,0,0), 4, 4, wood);
	cLightingTestScene::AddPatch(vTris, cVector3f(-4,4,-5), cVector3f(8,0,0), cVector3f(0,0,10), 4, 4, stone);
	cLightingTestScene::AddPatch(vTris, cVector3f(-4,0,-5), cVector3f(0,4,0), cVector3f(0,0,10), 4, 4, stone);
	cLightingTestScene::AddPatch(vTris, cVector3f(4,0,-5), cVector3f(0,0,10), cVector3f(0,4,0), 4, 4, stone);
	cLightingTestScene::AddPatch(vTris, cVector3f(-4,0,-5), cVector3f(8,0,0), cVector3f(0,4,0), 4, 4, stone);
	cLightingTestScene::AddPatch(vTris, cVector3f(-4,0,5), cVector3f(0,4,0), cVector3f(8,0,0), 4, 4, stone);
	cLightingTestScene::AddBox(vTris, cVector3f(1.2f,0,-2.5f), cVector3f(2.4f,0.8f,-1.7f), 1, wood);
	const int lSegments = 24;
	for(int i=0; i<lSegments; ++i)
	{
		const float fAngle = k2Pif * (float)i / lSegments;
		const cVector3f vOut(cosf(fAngle), 0, sinf(fAngle));
		AddSegment(vTris, vCentre + vOut*fRing - cVector3f(0,0.33f,0), vOut*0.16f, cVector3f(0,0.25f,0), cVector3f(-vOut.z,0,vOut.x)*(k2Pif*fRing/lSegments*1.05f), iron);
	}
	std::vector<cVector3f> vFlames;
	for(int i=0; i<4; ++i)
	{
		const cVector3f vOut(cosf(i*kPi2f), 0, sinf(i*kPi2f));
		vFlames.push_back(vCentre + vOut*fRing);
		AddSegment(vTris, vFlames[i] - cVector3f(0,0.13f,0), cVector3f(0.05f,0,0), cVector3f(0,0.18f,0), cVector3f(0,0,0.04f), wax);
		AddSegment(vTris, vCentre + vOut*(fRing*0.5f) - cVector3f(0,0.35f,0), vOut*fRing, cVector3f(0,0.04f,0), cVector3f(-vOut.z,0,vOut.x)*0.04f, iron);
	}
	AddSegment(vTris, cVector3f(vCentre.x, 3.15f, vCentre.z), cVector3f(0.04f,0,0), cVector3f(0,1.7f,0), cVector3f(0,0,0.04f), iron);
	scene.mvCamera = cVector3f(0, 1.6f, 3.6f);
	const int lWidth = 800, lHeight = 600;
	scene.CreateGBuffer(apGfx, lWidth, lHeight);

	iLighting *pLighting = apGfx->GetLighting();
	std::vector<unsigned char> vPixels[3];
	const char *pNames[3] = { "original", "chandelier", "chandelier_no_shadows" };
	for(int lType=0; lType<3; ++lType)
	{
		cLightingSettings settings = GetSettings(false, eShadowMapQuality_High, eShadowMapResolution_High);
		settings.mbPhysicalLight = lType > 0;
		pLighting->SetSettings(settings);
		pLighting->SetStaticGeometry(&vTris[0], (int)vTris.size());
		for(int i=0; i<120; ++i)
		{
			apGfx->GetCommandBuffer();
			pLighting->BeginFrame();
			if(lType==0)
			{
				cLightingLight lamp = cTestRoom::GetLight(vCentre, 1);
				const float vColor[4] = { 0.8f, 0.75f, 0.5f, 0.8f };
				memcpy(lamp.mvDiffuse, vColor, sizeof(vColor));
				lamp.mvParams[0] = 0.05f;
				lamp.mvPositionRadius[3] = 5.1f;
				lamp.mvParams[3] = fRing;
				pLighting->AddShadowLight(lamp);

				lamp.mvPositionRadius[0] = vCandle.x + 1.25f; lamp.mvPositionRadius[1] = vCandle.y; lamp.mvPositionRadius[2] = vCandle.z;
				lamp.mvPositionRadius[3] = 2.5f;
				lamp.mvParams[3] = 0;
				memcpy(lamp.mvShadowSource, vCandle.v, sizeof(float)*3);
				pLighting->AddShadowLight(lamp);
			}
			else
			{
				//Same as GetLightingFlame in RendererDeferred.cpp
				const cColor linear(powf(0.8f*0.75f, 2.2f), powf(0.75f*0.75f, 2.2f)*0.8f, powf(0.5f*0.75f, 2.2f)*0.6f, 1);
				for(int j=0; j<4; ++j)
				{
					cLightingLight flame = GetFlame(vFlames[j], 1, linear * (2.55f*2.55f / 4));
					flame.mvPositionRadius[3] = 5.1f * 1.6f;
					if(lType==2)	pLighting->AddDirectLight(flame);
					else			pLighting->AddShadowLight(flame);
				}
				cLightingLight candle = GetFlame(vCandle, 1, linear * (1.25f*1.25f));
				candle.mvPositionRadius[3] = 4;
				pLighting->AddShadowLight(candle);
			}

			apGfx->SetCurrentFrameBuffer(scene.mpAccumBuffer);
			apGfx->SetClearColor(cColor(0, 1));
			apGfx->ClearFrameBuffer(eClearFrameBufferFlag_Color);
			cLightingFrame frame;
			scene.GetFrame(&frame);
			iTexture *vGBuffer[4] = { scene.mvGBuffer[0], scene.mvGBuffer[1], scene.mvGBuffer[2], NULL };
			pLighting->RenderFrame(frame, vGBuffer, scene.mpFalloff, scene.mpAccumBuffer);
			if(i==119)
			{
				cBitmap *pBitmap = scene.CreateBitmap(apGfx);
				vPixels[lType].assign(pBitmap->GetData(0,0)->mpData, pBitmap->GetData(0,0)->mpData + lWidth*lHeight*4);
				hplDelete(pBitmap);
			}
			apGfx->SetCurrentFrameBuffer(NULL);
			apGfx->SwapBuffers();
		}
		if(asFolder != "") SavePicture(asFolder + "/" + pNames[lType] + ".bmp", vPixels[lType], lWidth, lHeight);
	}

	////////////////////////////
	// The ring must throw a shadow that can be seen on the ceiling, floor and walls
	int lShadow = 0;
	for(int i=0; i<lWidth*lHeight; ++i) if(vPixels[2][i*4] - vPixels[1][i*4] > 10) ++lShadow;
	printf("     the chandelier shadows %.1f%% of the picture\n", 100.0f * lShadow / (lWidth*lHeight));
	Check(lShadow > lWidth*lHeight/20, "chandelier casts shadows");

	apGfx->WaitAndFinishRendering();
	scene.Destroy(apGfx);
}

//----------------------------------------------------

/**
 * The haze around a flame, compared with a sum over many small steps along the view ray
 */
static void TestHaze(cTestRoom& aRoom, bool abSoftware)
{
	cLightingSettings settings = GetSettings(abSoftware, eShadowMapQuality_Medium, eShadowMapResolution_High);
	settings.mbPhysicalLight = true;
	settings.mfFogStrength = 4;
	aRoom.SetSettings(settings);
	TestDark(aRoom);

	const cVector3f vFlame(0, 2, -1);
	const char *pNames[3] = { "haze_off", "haze", "haze_box" };
	std::vector<unsigned char> vPixels[3];
	for(int i=0; i<3; ++i)
	{
		settings.mfFogStrength = i==0 ? 0.0f : 4.0f;
		aRoom.SetSettings(settings);
		aRoom.Begin();
		aRoom.mpLighting->AddDirectLight(GetFlame(vFlame, 0, cColor(0.5f, 1)));
		//Right below the flame, so the air under it is in the shadow
		if(i==2) aRoom.AddCube(cVector3f(0,1.5f,-1), cVector3f(1.5f,0.1f,1.5f), true);
		aRoom.End();
		aRoom.Read(pNames[i]);
		aRoom.Swap();
		vPixels[i] = aRoom.mvPixels;
	}

	////////////////////////////
	// Brightness, at three distances to the side of the flame
	bool bExact = true;
	for(int i=1; i<=3; ++i)
	{
		const int lX = glSize/2 + i*18, lY = glSize/2;
		cVector3f vDir((lX+0.5f)/glSize*2-1, (lY+0.5f)/glSize*2-1, -1);
		const float fLength = vDir.Length() * 9;	//To the wall at the back
		vDir.Normalize();
		double fSum = 0;
		const int lSteps = 20000;
		for(int j=0; j<lSteps; ++j)
		{
			const cVector3f vPos = aRoom.mScene.mvCamera + vDir * (fLength * (j+0.5f)/lSteps);
			const float fDistSqr = cMath::Vector3DistSqr(vPos, vFlame);
			const float fEdge = cMath::Max(1.0f - fDistSqr*fDistSqr / 10000.0f, 0.0f);
			fSum += fEdge*fEdge / (fDistSqr + 0.04f) * fLength / lSteps;
		}
		const float fExpected = (float)fSum * 0.5f * 0.0045f * 4;
		const float fHaze = powf(vPixels[1][(lY*glSize+lX)*4] / 255.0f, 2.2f) - powf(vPixels[0][(lY*glSize+lX)*4] / 255.0f, 2.2f);
		printf("     haze %.4f, expected %.4f\n", fHaze, fExpected);
		if(fabsf(fHaze - fExpected) > fExpected * 0.2f) bExact = false;
	}
	Check(bExact, "brightness of the haze");

	////////////////////////////
	// Shadows in the air. The wall behind is the same with and without the box there, as only haze is compared.
	settings.mfFogStrength = 0;
	aRoom.SetSettings(settings);
	aRoom.Begin();
	aRoom.mpLighting->AddDirectLight(GetFlame(vFlame, 0, cColor(0.5f, 1)));
	aRoom.End();
	aRoom.Read("haze_none");
	aRoom.Swap();
	float vHaze[2][2] = {{0,0},{0,0}};
	for(int i=0; i<2; ++i)
	for(int j=0; j<2; ++j)
	for(int x=-10; x<=10; ++x)
	{
		const int lIdx = ((glSize/2 + (j==0 ? 30 : -30))*glSize + glSize/2 + x)*4;
		vHaze[i][j] += (powf(vPixels[i+1][lIdx] / 255.0f, 2.2f) - powf(aRoom.mvPixels[lIdx] / 255.0f, 2.2f)) / 21;
	}
	printf("     above the flame %.4f and with a box below it %.4f, below %.4f and %.4f\n", vHaze[0][0], vHaze[1][0], vHaze[0][1], vHaze[1][1]);
	Check(vHaze[1][1] < vHaze[0][1]*0.6f && vHaze[1][0] > vHaze[0][0]*0.8f, "shadows in the haze");

	////////////////////////////
	// A flame behind the wall. The indirect light always changes a little, so the haze is turned on and off many times. Half of
	// the pictures without haze are compared with the other half, to know how much of the difference is something else.
	std::vector<int> vSums[3];
	for(int i=0; i<3; ++i) vSums[i].resize(vPixels[0].size(), 0);
	const int lRounds = 40;
	for(int i=0; i<60 + lRounds*4; ++i)
	{
		//None, haze, none, haze. Only the settings are changed, so the indirect light goes on.
		const int lTurn = i % 4;
		settings.mfFogStrength = lTurn & 1 ? 4.0f : 0.0f;
		aRoom.mpLighting->SetSettings(settings);
		aRoom.Begin();
		aRoom.mpLighting->AddShadowLight(GetFlame(cVector3f(0,2,-7), 1, cColor(0.5f, 1)));
		aRoom.End();
		if(i >= 60)
		{
			aRoom.Read("haze_wall");
			std::vector<int>& vSum = vSums[lTurn==0 ? 0 : (lTurn==2 ? 1 : 2)];
			for(size_t j=0; j<vSum.size(); ++j) vSum[j] += aRoom.mvPixels[j];
		}
		aRoom.Swap();
	}
	float fMostHaze = 0, fMostOther = 0;
	for(size_t i=0; i<vSums[0].size(); ++i)
	{
		if(i%4 == 3) continue;
		fMostHaze = cMath::Max(fMostHaze, (vSums[2][i] - vSums[0][i] - vSums[1][i]) / (2.0f*lRounds));
		fMostOther = cMath::Max(fMostOther, fabsf((float)(vSums[1][i] - vSums[0][i])) / lRounds);
	}
	printf("     flame behind the wall: most haze %.2f, difference without haze %.2f\n", fMostHaze, fMostOther);
	Check(fMostHaze <= 1, "no haze from a flame behind a wall");
}

//----------------------------------------------------

/**
 * Indirect light gathered on the screen, compared with the grid alone. A light that the normal renderer draws, so nothing else is added.
 */
static void TestDetailedIndirect(cTestRoom& aRoom, bool abSoftware)
{
	const cLightingLight light = GetFlame(cVector3f(0, 3.2f, 1), 0, cColor(6, 1));
	const cVector3f vUnderBox(-2, 0, -0.8f);
	float vAverage[2], vOpen[2], vBox[2];
	for(int lDetailed=0; lDetailed<2; ++lDetailed)
	{
		cLightingSettings settings = GetSettings(abSoftware, eShadowMapQuality_Medium, eShadowMapResolution_High);
		settings.mbPhysicalLight = true;
		settings.mbDetailedIndirectLight = lDetailed==1;
		aRoom.SetSettings(settings);
		for(int lBox=0; lBox<2; ++lBox)
		{
			float fMin = 1000, fMax = 0;
			for(int i=0; i<150; ++i)
			{
				aRoom.Begin();
				aRoom.mpLighting->AddLight(light);
				//Large and just above the floor
				if(lBox==1) aRoom.AddCube(cVector3f(-2,0.3f,-1), cVector3f(3,0.2f,3), true);
				aRoom.End();
				if(i >= 100 && i % 10 == 9)
				{
					aRoom.Read(tString(lDetailed ? "gather" : "grid") + (lBox ? "_box" : ""));
					fMin = cMath::Min(fMin, aRoom.GetAverage());
					fMax = cMath::Max(fMax, aRoom.GetAverage());
				}
				aRoom.Swap();
			}
			if(lBox==1)
			{
				vBox[lDetailed] = aRoom.GetColor(vUnderBox).x;
				continue;
			}
			vOpen[lDetailed] = aRoom.GetColor(vUnderBox).x;
			vAverage[lDetailed] = aRoom.GetAverage();
			if(lDetailed==0) continue;
			Check(fMax - fMin < 0.02f * fMax + 0.1f, "detailed indirect light is stable");

			////////////////////////////
			// Noise: pixels next to each other in the middle of the floor and the back wall
			double fNoise = 0;
			int lCount = 0;
			for(int y=20; y<glSize-20; ++y) for(int x=100; x<156; ++x)
			{
				const int lA = aRoom.mvPixels[(y*glSize+x)*4+1], lB = aRoom.mvPixels[(y*glSize+x+8)*4+1];
				if(lA > 20 && abs(lA-lB) < 30){ fNoise += abs(lA-lB); ++lCount; }
			}
			printf("     difference between pixels close to each other %.2f\n", fNoise / cMath::Max(lCount, 1));
			Check(fNoise / cMath::Max(lCount, 1) < 2.5, "detailed indirect light has little noise");

			////////////////////////////
			// Walk to the side, then compare with a picture from the same place that had time to settle
			std::vector<unsigned char> vMoving;
			const cVector3f vCamera = aRoom.mScene.mvCamera;
			for(int i=0; i<60; ++i)
			{
				if(i <= 20)
				{
					//What the camera sees is made again for each step
					aRoom.mpGfx->WaitAndFinishRendering();
					aRoom.mScene.Destroy(aRoom.mpGfx);
					aRoom.mScene.mvCamera = vCamera + cVector3f(0.02f*(20-i),0,0);
					aRoom.mScene.CreateGBuffer(aRoom.mpGfx, glSize, glSize);
				}
				aRoom.Begin();
				aRoom.mpLighting->AddLight(light);
				aRoom.End();
				if(i==20 || i==59) aRoom.Read("gather_moving");
				if(i==20) vMoving = aRoom.mvPixels;
				aRoom.Swap();
			}
			int lDifferent = 0;
			for(size_t i=0; i<vMoving.size(); ++i) if(abs((int)vMoving[i] - (int)aRoom.mvPixels[i]) > 8) ++lDifferent;
			printf("     %d of %d values are different after moving\n", lDifferent, (int)vMoving.size());
			Check(lDifferent < (int)vMoving.size()/100, "detailed indirect light while the camera moves");
		}
	}
	printf("     average: grid %.2f, detailed %.2f\n     floor: grid %.1f and under a box %.1f, detailed %.1f and %.1f\n",
			vAverage[0], vAverage[1], vOpen[0], vBox[0], vOpen[1], vBox[1]);
	Check(fabsf(vAverage[1] - vAverage[0]) < vAverage[0]*0.15f, "detailed indirect light is as bright as the grid");
	Check(vBox[1] < vOpen[1]*0.6f && vBox[1] < vBox[0]*0.8f, "less indirect light under a box");
}

//----------------------------------------------------

/**
 * What rays know about a texture: the average color and what is cut out
 */
static void TestTextures(cLowLevelGraphicsVulkan *apGfx)
{
	//Left block is red and the right one blue. The lower half of the right one is cut out.
	const unsigned char vDXT1[16] = {	0x00,0xF8, 0x00,0x00, 0,0,0,0,
										0x00,0x00, 0x1F,0x00, 0x55,0x55,0xFF,0xFF };
	const unsigned char vDXT5[32] = {	255,0, 0,0,0,0,0,0, 0x00,0xF8, 0x00,0x00, 0,0,0,0,
										255,0, 0,0,0,0x49,0x92,0x24, 0x1F,0x00, 0x00,0x00, 0,0,0,0 };
	for(int i=0; i<2; ++i)
	{
		cBitmap bitmap;
		bitmap.SetSize(cVector3l(8,4,1));
		bitmap.SetPixelFormat(i==0 ? ePixelFormat_DXT1 : ePixelFormat_DXT5);
		bitmap.SetIsCompressed(true);
		bitmap.SetUpData(1, 1);
		if(i==0)	bitmap.GetData(0,0)->SetData(vDXT1, sizeof(vDXT1));
		else		bitmap.GetData(0,0)->SetData(vDXT5, sizeof(vDXT5));

		iTexture *pTexture = apGfx->CreateTexture("Compressed", eTextureType_2D, eTextureUsage_Normal);
		pTexture->SetUseMipMaps(false);
		pTexture->CreateFromBitmap(&bitmap);
		cColor average(0, 1);
		const bool bHasColor = pTexture->GetAverageColor(average);
		printf("     average color %.2f %.2f %.2f\n", average.r, average.g, average.b);
		Check(bHasColor && average.r > 0.4f && average.r < 0.6f && average.g < 0.01f && average.b > 0.2f && average.b < 0.6f, "average color of a compressed texture");
		Check(pTexture->IsOpaqueAt(0.2f, 0.9f) && pTexture->IsOpaqueAt(0.8f, 0.2f) && pTexture->IsOpaqueAt(1.8f, -0.1f)==false, "alpha of a compressed texture");
		hplDelete(pTexture);
	}
}

//----------------------------------------------------

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_lighting_test.log"));

	cLowLevelGraphicsVulkan *pGfx = hplNew(cLowLevelGraphicsVulkan, ());
	if(pGfx->InitOffscreen(64, 64, true)==false)
	{
		printf("FAIL init\n");
		return 1;
	}

	{
		if(argc > 2) gsParts = argv[2];
		if(RunPart("common")) TestTextures(pGfx);
		if(RunPart("common") && pGfx->GetDevice()->GetRayQuerySupported()) TestChandelier(pGfx, argc > 1 ? argv[1] : "");

		cTestRoom room(pGfx);
		if(argc > 1) room.msFolder = argv[1];

		std::vector<unsigned char> vHardwarePixels;
		for(int lSoftware = pGfx->GetDevice()->GetRayQuerySupported() ? 0 : 1; lSoftware<2; ++lSoftware)
		{
			const bool bSoftware = lSoftware==1;
			printf("\nRays in %s\n", bSoftware ? "software" : "hardware");
			room.msPrefix = bSoftware ? "sw_" : "hw_";

			const tString sSuffix = bSoftware ? "_sw" : "_hw";
			if(RunPart("basic" + sSuffix))
			{
				room.SetSettings(GetSettings(bSoftware, eShadowMapQuality_Medium, eShadowMapResolution_High));
				TestDark(room);
				TestShadows(room);
				TestAnimation(room, bSoftware);
				TestSoftEdges(room, bSoftware);
				TestIndirect(room, bSoftware);
				TestQuality(room, bSoftware);
			}
			if(RunPart("physical" + sSuffix))
			{
				TestPhysicalLight(room, bSoftware);
				TestHaze(room, bSoftware);
				TestDetailedIndirect(room, bSoftware);
			}
			if(RunPart("compare")==false) continue;

			////////////////////////////
			// Same picture both ways
			room.SetSettings(GetSettings(bSoftware, eShadowMapQuality_High, eShadowMapResolution_Medium));
			for(int i=0; i<100; ++i)
			{
				room.Begin();
				room.mpLighting->AddShadowLight(cTestRoom::GetLight(cVector3f(1,3.2f,-1), 1));
				room.mpLighting->AddShadowLight(cTestRoom::GetLight(cVector3f(-3,1.5f,-3), 1));
				room.AddCube(cVector3f(-0.5f,0.8f,-2), cVector3f(1,1.6f,0.6f), true);
				room.End();
				if(i==99) room.Read("final");
				room.Swap();
			}
			if(bSoftware==false) vHardwarePixels = room.mvPixels;
			else if(vHardwarePixels.empty()==false)
			{
				int lDifferent = 0;
				for(size_t i=0; i<vHardwarePixels.size(); ++i) if(abs((int)vHardwarePixels[i] - (int)room.mvPixels[i]) > 12) ++lDifferent;
				printf("     %d of %d values are different\n", lDifferent, (int)vHardwarePixels.size());
				Check(lDifferent < (int)vHardwarePixels.size()/200, "software and hardware give the same picture");
			}
		}
	}

	int lValidationErrors = pGfx->GetDevice()->GetValidationErrorCount();
	printf("\nValidation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");
	hplDelete(pGfx);

	if(glFailures==0)	printf("ALL PASSED\n");
	else				printf("%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
