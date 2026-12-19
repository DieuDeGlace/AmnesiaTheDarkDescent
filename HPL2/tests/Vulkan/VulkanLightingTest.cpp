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

//Milestone 1d test: per-frame light packet buffer, frame data and G-buffer hook storage.
//Offscreen, no window. Run with no arguments. Exit code 0 = pass.

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanLighting.h"
#include "graphics/Lighting.h"

#include "system/LowLevelSystem.h"

#include <cstdio>
#include <cstring>

using namespace hpl;

//The engine's own entry point (WinMain) calls this. The test is a console program with its own
//main, so this is never called, it is only needed to link the engine library.
int hplMain(const tString &asCommandLine){ return 0;}

static int glFailures = 0;

static void Check(bool abX, const char *asWhat)
{
	printf("%s %s\n", abX ? "PASS" : "FAIL", asWhat);
	if(abX==false) ++glFailures;
}

static cLightingLight MakeLight(float afX, float afRadius, float afR, float afG, float afB)
{
	cLightingLight light;
	memset(&light, 0, sizeof(light));
	light.mvPositionRadius[0] = afX;
	light.mvPositionRadius[1] = 2.0f;
	light.mvPositionRadius[2] = -3.0f;
	light.mvPositionRadius[3] = afRadius;
	light.mvDirectionHalfAngle[2] = 1.0f;
	light.mvDirectionHalfAngle[3] = 0.5f;
	light.mvDiffuse[0] = afR;
	light.mvDiffuse[1] = afG;
	light.mvDiffuse[2] = afB;
	light.mvDiffuse[3] = 1.0f;
	light.mvParams[0] = 0.05f;
	light.mvParams[1] = (float)eLightingLightType_Spot;
	light.mvParams[2] = 1.0f;
	return light;
}

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_lighting_test.log"));

	cVulkanDevice device;
	cVulkanDeviceSettings settings;
	settings.mbValidation = true;
	if(device.Init(settings)==false)
	{
		printf("FAIL device init\n");
		return 1;
	}

	cVulkanLighting lighting;
	Check(lighting.Init(&device), "lighting init");
	Check(lighting.IsAvailable(), "lighting available");

	VkCommandBuffer cmd = device.BeginFrame();
	(void)cmd;
	lighting.BeginFrame();
	Check(lighting.GetLightCount()==0, "light count starts at zero");

	cLightingLight lightA = MakeLight(1.0f, 10.0f, 1.0f, 0.5f, 0.25f);
	cLightingLight lightB = MakeLight(-4.0f, 6.0f, 0.2f, 0.4f, 0.8f);
	lighting.AddLight(lightA);
	lighting.AddLight(lightB);
	Check(lighting.GetLightCount()==2, "two lights added");

	const cLightingLight *pData = lighting.GetLightData();
	bool bPacketsOk = pData != NULL &&
						memcmp(&pData[0], &lightA, sizeof(cLightingLight))==0 &&
						memcmp(&pData[1], &lightB, sizeof(cLightingLight))==0;
	Check(bPacketsOk, "light packets uploaded to mapped buffer");
	Check(lighting.GetLightBuffer()!=VK_NULL_HANDLE, "light buffer exists");
	Check(lighting.GetFrameBuffer()!=VK_NULL_HANDLE, "frame buffer exists");

	//Overflow is clamped, never written past the end.
	lighting.BeginFrame();
	for(int i=0; i<cVulkanLighting::klMaxLights + 32; ++i)
	{
		cLightingLight light = MakeLight((float)i, 1.0f, 1.0f, 1.0f, 1.0f);
		lighting.AddLight(light);
	}
	Check(lighting.GetLightCount()==cVulkanLighting::klMaxLights, "light capacity clamps");

	//Frame and G-buffer data
	lighting.BeginFrame();
	lighting.AddLight(lightA);
	lighting.AddLight(lightB);

	cLightingFrame frame;
	memset(&frame, 0, sizeof(frame));
	for(int i=0; i<16; ++i)
	{
		frame.mvView[i] = (float)(100 + i);
		frame.mvProjection[i] = (float)(200 + i);
	}
	frame.mfNearPlane = 0.05f;
	frame.mfFarPlane = 100.0f;
	frame.mlScreenWidth = 1920;
	frame.mlScreenHeight = 1080;

	const iTexture *pTextures[4] = { NULL, NULL, NULL, NULL };
	lighting.SetGBuffer(frame, pTextures, NULL, NULL);
	Check(lighting.HasGBuffer(), "G-buffer frame accepted");

	const float *pFrameFloats = (const float*)lighting.GetFrameData();
	bool bViewOk = pFrameFloats != NULL;
	for(int i=0; i<16 && bViewOk; ++i)
	{
		if(pFrameFloats[i] != frame.mvView[i] || pFrameFloats[16 + i] != frame.mvProjection[i]) bViewOk = false;
	}
	Check(bViewOk, "view and projection matrices stored");
	Check(pFrameFloats!=NULL && pFrameFloats[32]==frame.mfNearPlane && pFrameFloats[33]==frame.mfFarPlane, "near and far planes stored");

	const int *pFrameInts = pFrameFloats ? (const int*)(pFrameFloats + 34) : NULL;
	Check(pFrameInts!=NULL && pFrameInts[0]==1920 && pFrameInts[1]==1080 && pFrameInts[2]==2,
			"screen size and light count stored");

	lighting.RenderFrame();
	Check(lighting.WasRendered(), "RenderFrame marks the frame");

	device.EndFrame();
	device.WaitIdle();

	////////////////////////////
	// Static world geometry BVH
	cLightingTriangle vGeometry[2];
	memset(vGeometry, 0, sizeof(vGeometry));
	vGeometry[0].mvP0[0] = -10.0f; vGeometry[0].mvP1[0] = 10.0f; vGeometry[0].mvP1[2] = 10.0f;
	vGeometry[0].mvP2[0] = -10.0f; vGeometry[0].mvP2[2] = 10.0f;
	vGeometry[1].mvP0[1] = 1.0f; vGeometry[1].mvP1[1] = 2.0f; vGeometry[1].mvP1[2] = 3.0f;

	lighting.SetStaticGeometry(vGeometry, 2);
	Check(lighting.GetStaticTriangleCount()==2, "static geometry triangle count");
	Check(lighting.GetStaticBvh().GetNodeCount() > 0, "static geometry BVH nodes");
	Check(lighting.GetStaticNodeBuffer()!=VK_NULL_HANDLE, "static geometry node buffer exists");
	Check(lighting.GetStaticTriangleBuffer()!=VK_NULL_HANDLE, "static geometry triangle buffer exists");
	if(device.GetRayQuerySupported())
		Check(lighting.GetAccelHandle()!=VK_NULL_HANDLE, "static geometry acceleration structure exists");

	lighting.SetStaticGeometry(vGeometry, 1);
	Check(lighting.GetStaticTriangleCount()==1, "static geometry can be replaced");
	lighting.SetStaticGeometry(NULL, 0);
	Check(lighting.GetStaticTriangleCount()==0, "static geometry can be cleared");

	//Dynamic geometry
	lighting.SetStaticGeometry(vGeometry, 2);
	lighting.SetDynamicGeometry(vGeometry, 1);
	Check(lighting.GetDynamicTriangleCount()==1, "dynamic geometry triangle count");
	Check(lighting.GetDynamicNodeBuffer()!=VK_NULL_HANDLE, "dynamic geometry node buffer exists");
	Check(lighting.GetDynamicTriangleBuffer()!=VK_NULL_HANDLE, "dynamic geometry triangle buffer exists");
	lighting.SetDynamicGeometry(vGeometry, 2);
	Check(lighting.GetDynamicTriangleCount()==2, "dynamic geometry can be updated");
	lighting.SetDynamicGeometry(NULL, 0);
	Check(lighting.GetDynamicTriangleCount()==0, "dynamic geometry can be cleared");

	lighting.Destroy();
	int lValidationErrors = device.GetValidationErrorCount();
	device.Destroy();

	printf("Validation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");

	printf(glFailures==0 ? "ALL PASSED\n" : "%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
