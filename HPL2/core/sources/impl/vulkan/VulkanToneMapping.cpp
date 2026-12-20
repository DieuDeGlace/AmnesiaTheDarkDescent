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

#include "impl/vulkan/VulkanToneMapping.h"

#include "impl/vulkan/LowLevelGraphicsVulkan.h"
#include "impl/vulkan/VulkanTexture.h"

#include "math/Math.h"
#include "system/LowLevelSystem.h"

#include <math.h>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// SHADERS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static const char *gpToneMappingPass =
R"GLSL(#version 450
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 0, rgba16f) uniform image2D gColorMap;

layout(push_constant) uniform cFrame
{
	ivec4 vSize;	//xy size, z if the curve is used
	vec4 vCurve;	//x exposure, y brightness of the brightest light, z brightest color that still makes a difference
} gFrame;

//The curve needs linear light, but the colors in the game are made for the screen
const float kGamma = 2.2;

vec3 GetCurve(vec3 avX)
{
	const float A = 0.15;	//Shoulder strength
	const float B = 0.50;	//Linear strength
	const float C = 0.10;	//Linear angle
	const float D = 0.20;	//Toe strength
	const float E = 0.02;	//Toe numerator
	const float F = 0.30;	//Toe denominator
	return (avX * (A * avX + C * B) + D * E) / (avX * (A * avX + B) + D * F) - E / F;
}

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vSize.xy))) return;

	vec4 vColor = imageLoad(gColorMap, vPixel);
	if(any(isnan(vColor))) vColor = vec4(0.0);
	vColor = max(vColor, vec4(0.0));

	if(gFrame.vSize.z != 0)
	{
		//Nothing above this gets any brighter, and it keeps the numbers small
		vec3 vLinear = pow(min(vColor.rgb, vec3(gFrame.vCurve.z)), vec3(kGamma));
		vec3 vWhite = GetCurve(vec3(pow(gFrame.vCurve.z, kGamma) * gFrame.vCurve.x));
		vColor.rgb = gFrame.vCurve.y * pow(max(GetCurve(vLinear * gFrame.vCurve.x) / vWhite, vec3(0.0)), vec3(1.0 / kGamma));
	}
	imageStore(gColorMap, vPixel, min(vColor, vec4(1.0)));
}
)GLSL";

	//-----------------------------------------------------------------------

	/**
	 * Same layout as cFrame in the shader
	 */
	class cToneMappingGpuFrame
	{
	public:
		int mvSize[4];
		float mvCurve[4];
	};

	static const float gfGamma = 2.2f;
	static const float gfBrightestColor = 6.0f;
	static const float gfSameColor = 0.2f;	//The curve does not change this color, and darker ones only a little

	/**
	 * Same as GetCurve in the shader
	 */
	static float GetCurve(float afX)
	{
		return (afX * (0.15f * afX + 0.05f) + 0.004f) / (afX * (0.15f * afX + 0.5f) + 0.06f) - 0.02f / 0.3f;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanToneMapping::cVulkanToneMapping()
	{
		mpGfx = NULL;
		mpDevice = NULL;
		mbActive = true;
		mbFormatWarned = false;
		SetMaxBrightness(0.85f);
	}

	cVulkanToneMapping::~cVulkanToneMapping()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanToneMapping::Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice)
	{
		Destroy();

		cVulkanComputeBinding binding(0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
		if(mPass.Create(apDevice, apGfx->GetShaderCompiler(), gpToneMappingPass, "ToneMapping", &binding, 1, sizeof(cToneMappingGpuFrame))==false) return false;

		mpGfx = apGfx;
		mpDevice = apDevice;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanToneMapping::Destroy()
	{
		if(mpDevice==NULL) return;

		mpDevice->WaitIdle();
		mPass.Destroy();
		mpDevice = NULL;
		mpGfx = NULL;
	}

	//-----------------------------------------------------------------------

	void cVulkanToneMapping::SetMaxBrightness(float afX)
	{
		mfMaxBrightness = cMath::Clamp(afX, 0.5f, 1.0f);

		//Find the exposure where gfSameColor does not change. More exposure always makes it brighter
		const float fWanted = powf(gfSameColor / mfMaxBrightness, gfGamma);
		float fMin = 0, fMax = 100;
		for(int i=0; i<40; ++i)
		{
			mfExposure = (fMin + fMax) * 0.5f;
			float fColor = GetCurve(powf(gfSameColor, gfGamma) * mfExposure) / GetCurve(powf(gfBrightestColor, gfGamma) * mfExposure);
			if(fColor < fWanted)	fMin = mfExposure;
			else					fMax = mfExposure;
		}
	}

	//-----------------------------------------------------------------------

	void cVulkanToneMapping::Render(const cVector2l& avSize, iTexture *apColor)
	{
		if(mpDevice==NULL) return;

		VkImageView colorView = cVulkanTexture::GetStorageView(apColor, VK_FORMAT_R16G16B16A16_SFLOAT);
		if(!colorView)
		{
			if(mbFormatWarned==false) Warning("Tone mapping needs a 64 bit RGBA texture\n");
			mbFormatWarned = true;
			return;
		}

		//Compute is not allowed while rendering
		mpGfx->EndRendering();
		VkCommandBuffer cmd = mpGfx->GetCommandBuffer();

		const cToneMappingGpuFrame frame = { { avSize.x, avSize.y, mbActive ? 1 : 0, 0 }, { mfExposure, mfMaxBrightness, gfBrightestColor, 0 } };
		cVulkanComputeResources resources;
		resources.SetConstants(&frame, sizeof(frame));
		resources.SetImage(0, colorView);
		mPass.Dispatch(cmd, resources, (unsigned int)(avSize.x + 7) / 8, (unsigned int)(avSize.y + 7) / 8);

		mpGfx->FullBarrier();
	}

	//-----------------------------------------------------------------------

}
