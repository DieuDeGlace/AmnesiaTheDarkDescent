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
//Lighting benchmark: CPU and GPU time of the lighting layer in a synthetic hall at 1920x1080.
//Nothing is shown on screen. Arguments, all optional: <lighting quality 0-3> <shadow quality 0-2> <shadow resolution 0-2>
//<software rays 0-1> <radius of the lights in meters> <radius of the ring of flames in meters> <physical light 0-1>
//<file with another scene, see cLightingTestScene::LoadScene> <file to save a picture to, raw RGBA> <strength of the haze, 1 is normal> <detailed indirect light 0-1>

#include "LightingTestScene.h"

#include "system/LowLevelSystem.h"
#include "system/Platform.h"

#include <algorithm>
#include <chrono>

int hplMain(const tString &asCommandLine){ return 0;}

static double GetMs()
{
	using namespace std::chrono;
	return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_lighting_benchmark.log"));

	cLowLevelGraphicsVulkan *pGfx = hplNew(cLowLevelGraphicsVulkan, ());
	if(pGfx->InitOffscreen(64, 64, false)==false) return 1;

	cLightingSettings settings;
	if(argc > 1) settings.mQuality = (eLightingQuality)atoi(argv[1]);
	if(argc > 2) settings.mShadowQuality = (eShadowMapQuality)atoi(argv[2]);
	if(argc > 3) settings.mShadowResolution = (eShadowMapResolution)atoi(argv[3]);
	if(argc > 4) settings.mbSoftwareRays = atoi(argv[4]) != 0;
	if(argc > 7) settings.mbPhysicalLight = atoi(argv[7]) != 0;
	if(argc > 10) settings.mfFogStrength = (float)atof(argv[10]);
	if(argc > 11) settings.mbDetailedIndirectLight = atoi(argv[11]) != 0;
	pGfx->GetLighting()->SetSettings(settings);

	cLightingTestScene scene;
	if(argc > 8 && scene.LoadScene(argv[8])==false) return 1;
	if(argc <= 8) scene.CreateHall();
	if(argc > 5 && argc <= 8) for(size_t i=0; i<scene.mvLights.size(); ++i) scene.mvLights[i].mvPositionRadius[3] = (float)atof(argv[5]);
	if(argc > 6 && argc <= 8) for(size_t i=0; i<scene.mvLights.size(); ++i) scene.mvLights[i].mvParams[3] = (float)atof(argv[6]);
	scene.CreateGBuffer(pGfx, 1920, 1080);
	printf("%d static triangles, %d moving objects, %d lights\n", (int)scene.mvStatic.size(), (int)scene.mvObjects.size(), (int)scene.mvLights.size());

	std::vector<double> vCpu, vTotal;
	const int lWarmUp = 60;
	const int lFrames = 400;
	for(int i=0; i<lWarmUp + lFrames; ++i)
	{
		pGfx->GetCommandBuffer();
		pGfx->WaitAndFinishRendering();

		//Light is added each frame, so the picture must start with a black one
		if(i == lWarmUp + lFrames - 1)
		{
			pGfx->SetCurrentFrameBuffer(scene.mpAccumBuffer);
			pGfx->SetClearColor(cColor(0,0));
			pGfx->ClearFrameBuffer(eClearFrameBufferFlag_Color);
		}

		double fStart = GetMs();
		scene.Render(pGfx, i);
		double fCpu = GetMs();
		pGfx->SwapBuffers();
		pGfx->WaitAndFinishRendering();
		double fEnd = GetMs();

		if(i >= lWarmUp){ vCpu.push_back(fCpu - fStart); vTotal.push_back(fEnd - fStart); }
	}

	double fCpuSum=0, fTotalSum=0;
	for(size_t i=0; i<vTotal.size(); ++i){ fCpuSum += vCpu[i]; fTotalSum += vTotal[i]; }
	std::sort(vTotal.begin(), vTotal.end());
	printf("Lighting per frame: CPU %.2f ms, CPU+GPU %.2f ms, median %.2f, 99%% %.2f, worst %.2f\n",
			fCpuSum / lFrames, fTotalSum / lFrames, vTotal[lFrames/2], vTotal[lFrames*99/100], vTotal[lFrames-1]);

	cVulkanLighting *pLighting = static_cast<cVulkanLighting*>(pGfx->GetLighting());
	printf("GPU: geometry %.2f ms, probes %.2f ms, shadows %.2f ms, haze %.2f ms, indirect light %.2f ms, compose %.2f ms\n", pLighting->GetPassTime(eLightingPass_Geometry),
			pLighting->GetPassTime(eLightingPass_Probes), pLighting->GetPassTime(eLightingPass_Shadows), pLighting->GetPassTime(eLightingPass_Fog), pLighting->GetPassTime(eLightingPass_Gather), pLighting->GetPassTime(eLightingPass_Compose));

	if(argc > 9)
	{
		cBitmap *pBitmap = scene.CreateBitmap(pGfx);
		FILE *pFile = fopen(argv[9], "wb");
		if(pFile)
		{
			//Raw RGBA
			fwrite(pBitmap->GetData(0,0)->mpData, 1, 1920*1080*4, pFile);
			fclose(pFile);
		}
		hplDelete(pBitmap);
	}

	scene.Destroy(pGfx);
	hplDelete(pGfx);
	return 0;
}