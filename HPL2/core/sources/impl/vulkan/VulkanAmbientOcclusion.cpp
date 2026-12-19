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

#include "impl/vulkan/VulkanAmbientOcclusion.h"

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

	enum eAmbientOcclusionBinding
	{
		eAmbientOcclusionBinding_Color,
		eAmbientOcclusionBinding_Normal,
		eAmbientOcclusionBinding_Depth,
		eAmbientOcclusionBinding_SmallDepth,
		eAmbientOcclusionBinding_Occlusion,
		eAmbientOcclusionBinding_Filtered,
	};

	/**
	 * Same layout as cFrame in the shaders
	 */
	class cAmbientOcclusionGpuFrame
	{
	public:
		float mvFarPlane[4];
		int mvScreen[4];
		int mvSize[4];
		float mvRadius[4];
	};

	//-----------------------------------------------------------------------

	static const char *gpAmbientOcclusionCommon =
R"GLSL(#version 450
layout(local_size_x = 8, local_size_y = 8) in;

layout(push_constant) uniform cFrame
{
	vec4 vFarPlane;		//xy half size, z distance
	ivec4 vScreen;		//xy size, z how many times smaller the occlusion is
	ivec4 vSize;		//xy size of the occlusion, z pairs of samples
	vec4 vRadius;		//x at 1 meter, y min, z max in pixels of the occlusion. w how fast it gets dark
} gFrame;

//0-1 where 1 is the far plane. 0 where nothing has been drawn.
float UnpackDepth(vec4 avDepth)
{
	return dot(avDepth.rgb, vec3(1.0, 1.0 / 255.0, 1.0 / 65025.0));
}

//The pixel on the screen that a pixel in the occlusion is made for
ivec2 ToScreen(ivec2 avPixel)
{
	return min(avPixel * gFrame.vScreen.z + gFrame.vScreen.z / 2, gFrame.vScreen.xy - 1);
}

vec3 GetViewPos(ivec2 avScreenPixel, float afDepth)
{
	vec2 vScreenPos = (vec2(avScreenPixel) + 0.5) / vec2(gFrame.vScreen.xy) * 2.0 - 1.0;
	return vec3(vScreenPos * gFrame.vFarPlane.xy, -gFrame.vFarPlane.z) * afDepth;
}

//Depth and light in the same value, so that the filters only have to read one image
uint Pack(float afDepth, float afLight)
{
	return (uint(afDepth * 16777215.0) << 8) | uint(afLight * 255.0 + 0.5);
}

float UnpackDepth(uint alValue)
{
	return float(alValue >> 8) / 16777215.0;
}

float UnpackLight(uint alValue)
{
	return float(alValue & 255u) / 255.0;
}

//1 if a position is on the same flat surface and almost 0 if not
float GetSurfaceWeight(vec3 avPos, vec3 avNormal, vec3 avOtherPos)
{
	return max(1.0 - abs(dot(avOtherPos - avPos, avNormal)) / (0.02 - avPos.z * 0.01), 0.0001);
}
)GLSL";

	//-----------------------------------------------------------------------

	//Unpacks the depth in the resolution of the occlusion, since it is read many times for each pixel
	static const char *gpAmbientOcclusionDepthPass =
R"GLSL(
layout(binding = 2, rgba8) readonly uniform image2D gDepthMap;
layout(binding = 3, r32f) writeonly uniform image2D gSmallDepthMap;

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vSize.xy))) return;

	float fDepth = UnpackDepth(imageLoad(gDepthMap, ToScreen(vPixel)));
	imageStore(gSmallDepthMap, vPixel, vec4(fDepth <= 0.0001 ? 1.0 : fDepth));
}
)GLSL";

	//-----------------------------------------------------------------------

	//Uses the same curve as the original SSAO, so that the game is as dark as it was meant to be.
	//Samples are taken in pairs on opposite sides. All pixels in a 4x4 block have different samples.
	static const char *gpAmbientOcclusionPass =
R"GLSL(
layout(binding = 3, r32f) readonly uniform image2D gSmallDepthMap;
layout(binding = 4, r32ui) writeonly uniform uimage2D gOcclusionMap;	//24 bits depth and 8 bits light

float GetDepth(ivec2 avPixel)
{
	return imageLoad(gSmallDepthMap, clamp(avPixel, ivec2(0), gFrame.vSize.xy - 1)).r;
}

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vSize.xy))) return;

	float fDepth = GetDepth(vPixel);
	float fMeters = fDepth * gFrame.vFarPlane.z;
	float fRadius = clamp(gFrame.vRadius.x / fMeters, gFrame.vRadius.y, gFrame.vRadius.z);

	//16 directions and 4 distances in each block
	float fDirNoise = float(((vPixel.x + vPixel.y) & 3) * 4 + (vPixel.x & 3)) / 16.0;
	float fDistNoise = float((vPixel.y - vPixel.x) & 3) / 4.0 + 0.125;

	float fSum = 0.0;
	for(int i = 0; i < gFrame.vSize.z; ++i)
	{
		//Even over a disk. A pair covers both sides, so the noise only has to turn it half way around.
		float fAngle = float(i) * 2.399963 + fDirNoise * 3.141593;
		float fDist = sqrt((float(i) + fDistNoise) / float(gFrame.vSize.z)) * fRadius;
		ivec2 vOffset = ivec2(round(vec2(cos(fAngle), sin(fAngle)) * fDist));

		//Light is lost where something is in front, but also a little where the surface is far behind
		vec2 vInFront = (fDepth - vec2(GetDepth(vPixel + vOffset), GetDepth(vPixel - vOffset))) * gFrame.vFarPlane.z * gFrame.vRadius.w;
		vec2 vLight = max(1.0 - vInFront, -0.7);
		fSum += dot(min(vLight * vLight, 1.0), vec2(0.5));
	}
	float fLight = fSum / float(gFrame.vSize.z);

	imageStore(gOcclusionMap, vPixel, uvec4(Pack(fDepth, fLight * fLight)));
}
)GLSL";

	//-----------------------------------------------------------------------

	//Puts the samples of a 4x4 block together, but only those on the same surface
	static const char *gpAmbientOcclusionFilterPass =
R"GLSL(
layout(binding = 1, rgba8) readonly uniform image2D gNormalMap;
layout(binding = 4, r32ui) readonly uniform uimage2D gOcclusionMap;
layout(binding = 5, r32ui) writeonly uniform uimage2D gFilteredMap;

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vSize.xy))) return;

	ivec2 vScreenPixel = ToScreen(vPixel);
	float fDepth = UnpackDepth(imageLoad(gOcclusionMap, vPixel).r);
	vec3 vPos = GetViewPos(vScreenPixel, fDepth);
	vec3 vNormal = normalize(imageLoad(gNormalMap, vScreenPixel).rgb * 2.0 - 1.0);

	float fSum = 0.0;
	float fWeightSum = 0.0;
	for(int y = -2; y < 2; ++y)
	for(int x = -2; x < 2; ++x)
	{
		ivec2 vSample = clamp(vPixel + ivec2(x, y), ivec2(0), gFrame.vSize.xy - 1);
		uint lValue = imageLoad(gOcclusionMap, vSample).r;
		vec3 vSamplePos = GetViewPos(ToScreen(vSample), UnpackDepth(lValue));
		float fWeight = GetSurfaceWeight(vPos, vNormal, vSamplePos);
		fSum += UnpackLight(lValue) * fWeight;
		fWeightSum += fWeight;
	}
	imageStore(gFilteredMap, vPixel, uvec4(Pack(fDepth, fSum / fWeightSum)));
}
)GLSL";

	//-----------------------------------------------------------------------

	//Darkens the color, in the resolution of the screen
	static const char *gpAmbientOcclusionApplyPass =
R"GLSL(
layout(binding = 0, rgba8) uniform image2D gColorMap;
layout(binding = 1, rgba8) readonly uniform image2D gNormalMap;
layout(binding = 2, rgba8) readonly uniform image2D gDepthMap;
layout(binding = 5, r32ui) readonly uniform uimage2D gFilteredMap;

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vScreen.xy))) return;

	float fLight = 0.0;
	if(gFrame.vScreen.z == 1)
	{
		fLight = UnpackLight(imageLoad(gFilteredMap, vPixel).r);
	}
	else
	{
		float fDepth = UnpackDepth(imageLoad(gDepthMap, vPixel));
		vec3 vPos = GetViewPos(vPixel, fDepth);
		vec3 vNormal = normalize(imageLoad(gNormalMap, vPixel).rgb * 2.0 - 1.0);

		//Bilinear, but only with what is on the same surface
		vec2 vCenter = vec2(vPixel - gFrame.vScreen.z / 2) / float(gFrame.vScreen.z);
		ivec2 vBase = ivec2(floor(vCenter));
		vec2 vFrac = vCenter - vec2(vBase);
		float fWeightSum = 0.0;
		for(int i = 0; i < 4; ++i)
		{
			ivec2 vOffset = ivec2(i & 1, i >> 1);
			ivec2 vSample = clamp(vBase + vOffset, ivec2(0), gFrame.vSize.xy - 1);
			uint lValue = imageLoad(gFilteredMap, vSample).r;
			vec2 vWeight = mix(1.0 - vFrac, vFrac, vec2(vOffset)) + 0.01;
			float fWeight = vWeight.x * vWeight.y * GetSurfaceWeight(vPos, vNormal, GetViewPos(ToScreen(vSample), UnpackDepth(lValue)));
			fLight += UnpackLight(lValue) * fWeight;
			fWeightSum += fWeight;
		}
		fLight /= fWeightSum;
	}

	vec4 vColor = imageLoad(gColorMap, vPixel);
	vColor.rgb *= fLight;
	imageStore(gColorMap, vPixel, vColor);
}
)GLSL";

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanAmbientOcclusion::cVulkanAmbientOcclusion()
	{
		mpGfx = NULL;
		mpDevice = NULL;
		mbFormatWarned = false;
		mvImageSize = cVector2l(0,0);
	}

	cVulkanAmbientOcclusion::~cVulkanAmbientOcclusion()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanAmbientOcclusion::Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice)
	{
		Destroy();

		mpGfx = apGfx;
		mpDevice = apDevice;

		const int vDepthBindings[] = { eAmbientOcclusionBinding_Depth, eAmbientOcclusionBinding_SmallDepth };
		const int vOcclusionBindings[] = { eAmbientOcclusionBinding_SmallDepth, eAmbientOcclusionBinding_Occlusion };
		const int vFilterBindings[] = { eAmbientOcclusionBinding_Normal, eAmbientOcclusionBinding_Occlusion, eAmbientOcclusionBinding_Filtered };
		const int vApplyBindings[] = {	eAmbientOcclusionBinding_Color, eAmbientOcclusionBinding_Normal, eAmbientOcclusionBinding_Depth,
										eAmbientOcclusionBinding_Filtered };

		if(	CreatePass(mDepthPass, "AmbientOcclusionDepth", gpAmbientOcclusionDepthPass, vDepthBindings, 2)==false ||
			CreatePass(mOcclusionPass, "AmbientOcclusion", gpAmbientOcclusionPass, vOcclusionBindings, 2)==false ||
			CreatePass(mFilterPass, "AmbientOcclusionFilter", gpAmbientOcclusionFilterPass, vFilterBindings, 3)==false ||
			CreatePass(mApplyPass, "AmbientOcclusionApply", gpAmbientOcclusionApplyPass, vApplyBindings, 4)==false)
		{
			Destroy();
			return false;
		}
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanAmbientOcclusion::Destroy()
	{
		if(mpDevice==NULL) return;

		mpDevice->WaitIdle();
		mDepthPass.Destroy();
		mOcclusionPass.Destroy();
		mFilterPass.Destroy();
		mApplyPass.Destroy();
		mDepthImage.Destroy(mpDevice);
		mOcclusionImage.Destroy(mpDevice);
		mFilteredImage.Destroy(mpDevice);
		mvImageSize = cVector2l(0,0);
		mpDevice = NULL;
		mpGfx = NULL;
	}

	//-----------------------------------------------------------------------

	void cVulkanAmbientOcclusion::Render(	const cAmbientOcclusionSettings& aSettings, const cMatrixf& a_mtxProjection, float afFarPlane,
											const cVector2l& avSize, iTexture *apColor, iTexture *apNormal, iTexture *apDepth)
	{
		if(mpDevice==NULL) return;

		VkImageView colorView = cVulkanTexture::GetStorageView(apColor);
		VkImageView normalView = cVulkanTexture::GetStorageView(apNormal);
		VkImageView depthView = cVulkanTexture::GetStorageView(apDepth);
		if(!colorView || !normalView || !depthView)
		{
			if(mbFormatWarned==false) Warning("Ambient occlusion needs 32 bit RGBA for the G-buffer\n");
			mbFormatWarned = true;
			return;
		}

		//Compute is not allowed while rendering
		mpGfx->EndRendering();
		VkCommandBuffer cmd = mpGfx->GetCommandBuffer();

		const int lDiv = cMath::Max(aSettings.mlSizeDiv, 1);
		const cVector2l vSize((avSize.x + lDiv-1) / lDiv, (avSize.y + lDiv-1) / lDiv);
		if(CreateImages(cmd, vSize)==false) return;

		////////////////////////////
		// Set up data
		//The original shader always reads the same part of its sample texture. With the default number of samples
		//that is the inner third of the area, so this is the radius it has in practice.
		const float fRadiusScale = sqrtf(1.0f / 3.0f) * (float)vSize.y;

		cAmbientOcclusionGpuFrame frame = {};
		frame.mvFarPlane[0] = afFarPlane / a_mtxProjection.m[0][0];
		frame.mvFarPlane[1] = afFarPlane / a_mtxProjection.m[1][1];
		frame.mvFarPlane[2] = afFarPlane;
		frame.mvScreen[0] = avSize.x;
		frame.mvScreen[1] = avSize.y;
		frame.mvScreen[2] = lDiv;
		frame.mvSize[0] = vSize.x;
		frame.mvSize[1] = vSize.y;
		frame.mvSize[2] = cMath::Max(aSettings.mlSamples / 2, 1);
		frame.mvRadius[0] = aSettings.mfRadiusMul * fRadiusScale;
		frame.mvRadius[1] = aSettings.mfRadiusMin * fRadiusScale;
		frame.mvRadius[2] = aSettings.mfRadiusMax * fRadiusScale;
		frame.mvRadius[3] = aSettings.mfDepthDiffMul;

		cVulkanComputeResources resources;
		resources.SetConstants(&frame, sizeof(frame));
		resources.SetImage(eAmbientOcclusionBinding_Color, colorView);
		resources.SetImage(eAmbientOcclusionBinding_Normal, normalView);
		resources.SetImage(eAmbientOcclusionBinding_Depth, depthView);
		resources.SetImage(eAmbientOcclusionBinding_SmallDepth, mDepthImage.mView);
		resources.SetImage(eAmbientOcclusionBinding_Occlusion, mOcclusionImage.mView);
		resources.SetImage(eAmbientOcclusionBinding_Filtered, mFilteredImage.mView);

		////////////////////////////
		// Render
		const unsigned int lGroupsX = (unsigned int)(vSize.x + 7) / 8;
		const unsigned int lGroupsY = (unsigned int)(vSize.y + 7) / 8;
		mDepthPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
		cVulkanDevice::AddComputeBarrier(cmd);
		mOcclusionPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
		cVulkanDevice::AddComputeBarrier(cmd);
		mFilterPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
		cVulkanDevice::AddComputeBarrier(cmd);
		mApplyPass.Dispatch(cmd, resources, (unsigned int)(avSize.x + 7) / 8, (unsigned int)(avSize.y + 7) / 8);

		mpGfx->FullBarrier();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanAmbientOcclusion::CreatePass(cVulkanCompute& aPass, const char *asName, const char *asSource, const int *apBindings, int alBindingNum)
	{
		std::vector<cVulkanComputeBinding> vBindings;
		for(int i=0; i<alBindingNum; ++i) vBindings.push_back(cVulkanComputeBinding(apBindings[i], VK_DESCRIPTOR_TYPE_STORAGE_IMAGE));

		return aPass.Create(mpDevice, mpGfx->GetShaderCompiler(), tString(gpAmbientOcclusionCommon) + asSource, asName,
							&vBindings[0], alBindingNum, sizeof(cAmbientOcclusionGpuFrame));
	}

	//-----------------------------------------------------------------------

	bool cVulkanAmbientOcclusion::CreateImages(VkCommandBuffer aCmd, const cVector2l& avSize)
	{
		if(mOcclusionImage.mImage && avSize.x <= mvImageSize.x && avSize.y <= mvImageSize.y) return true;

		mDepthImage.Destroy(mpDevice);
		mOcclusionImage.Destroy(mpDevice);
		mFilteredImage.Destroy(mpDevice);
		mvImageSize = cVector2l(cMath::Max(avSize.x, mvImageSize.x), cMath::Max(avSize.y, mvImageSize.y));
		return	mDepthImage.Create(mpDevice, aCmd, mvImageSize.x, mvImageSize.y, 1, VK_FORMAT_R32_SFLOAT) &&
				mOcclusionImage.Create(mpDevice, aCmd, mvImageSize.x, mvImageSize.y, 1, VK_FORMAT_R32_UINT) &&
				mFilteredImage.Create(mpDevice, aCmd, mvImageSize.x, mvImageSize.y, 1, VK_FORMAT_R32_UINT);
	}

	//-----------------------------------------------------------------------

}
