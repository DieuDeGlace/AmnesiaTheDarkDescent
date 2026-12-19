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

//Ray traced point light direct shadow test: a point light contribution is added to the
//accumulation buffer when visible, and blocked when a dynamic occluder is in the TLAS.
//Offscreen, no window.

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanShaderCompiler.h"
#include "impl/vulkan/VulkanCompute.h"
#include "impl/vulkan/VulkanBvh.h"
#include "impl/vulkan/VulkanRayTracing.h"
#include "impl/vulkan/VulkanLightingShaders.h"

#include "system/LowLevelSystem.h"

#include <vma/vk_mem_alloc.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace hpl;

int hplMain(const tString &asCommandLine){ return 0;}

static int glFailures = 0;

static void Check(bool abX, const char *asWhat)
{
	printf("%s %s\n", abX ? "PASS" : "FAIL", asWhat);
	if(abX==false) ++glFailures;
}

class cTestFrame
{
public:
	float mvView[16];
	float mvProjection[16];
	float mfNearPlane;
	float mfFarPlane;
	int mlScreenWidth;
	int mlScreenHeight;
	int mlLightCount;
	int mlPadding[3];
	float mvInvView[16];
	float mvCameraPos[4];
};

class cTestImage
{
public:
	VkImage mImage;
	VmaAllocation mAlloc;
	VkImageView mView;
};

static bool CreateTestImage(cVulkanDevice &device, cTestImage &img, bool ab1D, int w, int h)
{
	VkImageCreateInfo imageInfo = {};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = ab1D ? VK_IMAGE_TYPE_1D : VK_IMAGE_TYPE_2D;
	imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
	imageInfo.extent.width = w;
	imageInfo.extent.height = ab1D ? 1 : h;
	imageInfo.extent.depth = 1;
	imageInfo.mipLevels = 1;
	imageInfo.arrayLayers = 1;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	imageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

	VmaAllocationCreateInfo allocInfo = {};
	allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if(vmaCreateImage(device.GetAllocator(), &imageInfo, &allocInfo, &img.mImage, &img.mAlloc, NULL)!=VK_SUCCESS) return false;

	VkImageViewCreateInfo viewInfo = {};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = img.mImage;
	viewInfo.viewType = ab1D ? VK_IMAGE_VIEW_TYPE_1D : VK_IMAGE_VIEW_TYPE_2D;
	viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
	viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	viewInfo.subresourceRange.levelCount = 1;
	viewInfo.subresourceRange.layerCount = 1;
	if(vkCreateImageView(device.GetDevice(), &viewInfo, NULL, &img.mView)!=VK_SUCCESS) return false;
	return true;
}

static void DestroyTestImage(cVulkanDevice &device, cTestImage &img)
{
	if(img.mView) vkDestroyImageView(device.GetDevice(), img.mView, NULL);
	if(img.mImage) vmaDestroyImage(device.GetAllocator(), img.mImage, img.mAlloc);
	img.mView = VK_NULL_HANDLE;
	img.mImage = VK_NULL_HANDLE;
}

static void ClearTestImage(cVulkanDevice &device, cTestImage &img, float r, float g, float b, float a)
{
	VkCommandBuffer cmd = device.BeginSingleTimeCommands();
	cVulkanDevice::TransitionImage(cmd, img.mImage, VK_IMAGE_ASPECT_COLOR_BIT,
									VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
									VK_PIPELINE_STAGE_2_NONE, 0,
									VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
	VkClearColorValue col = {};
	col.float32[0] = r; col.float32[1] = g; col.float32[2] = b; col.float32[3] = a;
	VkImageSubresourceRange range = {};
	range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	range.levelCount = 1;
	range.layerCount = 1;
	vkCmdClearColorImage(cmd, img.mImage, VK_IMAGE_LAYOUT_GENERAL, &col, 1, &range);
	device.EndSingleTimeCommands(cmd);
}

static cVulkanBvhTriangle MakeTri(float x0,float y0,float z0, float x1,float y1,float z1, float x2,float y2,float z2)
{
	cVulkanBvhTriangle t;
	memset(&t, 0, sizeof(t));
	t.mvP0[0]=x0; t.mvP0[1]=y0; t.mvP0[2]=z0; t.mvP0[3]=0.8f;
	t.mvP1[0]=x1; t.mvP1[1]=y1; t.mvP1[2]=z1; t.mvP1[3]=0.8f;
	t.mvP2[0]=x2; t.mvP2[1]=y2; t.mvP2[2]=z2; t.mvP2[3]=0.8f;
	return t;
}

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_point_shadow_test.log"));

	cVulkanDevice device;
	cVulkanDeviceSettings settings;
	settings.mbValidation = true;
	if(device.Init(settings)==false)
	{
		printf("FAIL device init\n");
		return 1;
	}
	printf("Device: %s\n", device.GetProperties().deviceName);
	printf("Ray query: %s\n", device.GetRayQuerySupported() ? "yes" : "no");
	if(device.GetRayQuerySupported()==false)
	{
		printf("Ray query not supported, point shadow test skipped\n");
		device.Destroy();
		return 0;
	}

	cVulkanShaderCompiler compiler;

	////////////////////////////
	// Static geometry: one dummy triangle far behind the camera so the TLAS exists
	std::vector<cVulkanBvhTriangle> vStatic;
	vStatic.push_back(MakeTri(-100,0,100, 100,0,100, 0,0,200));
	cVulkanBvh staticBvh;
	Check(staticBvh.Build(&vStatic[0], (int)vStatic.size()), "build static BVH");
	cVulkanAccelStructure accel;
	Check(accel.Create(&device, staticBvh.GetTriangles(), staticBvh.GetTriangleCount()), "create static acceleration structure");

	//Dynamic blocker between the pixel and the light
	std::vector<cVulkanBvhTriangle> vBlocker;
	vBlocker.push_back(MakeTri(2,5,-51, 4,5,-51, 4,5,-49));
	vBlocker.push_back(MakeTri(2,5,-51, 4,5,-49, 2,5,-49));
	cVulkanBvh blockerBvh;
	Check(blockerBvh.Build(&vBlocker[0], (int)vBlocker.size()), "build blocker BVH");

	////////////////////////////
	// G-buffer and accumulation images (16x16 RGBA8)
	cTestImage imgDiffuse, imgNormal, imgDepth, imgSpec, imgAccum, imgFalloff;
	Check(CreateTestImage(device, imgDiffuse, false, 16, 16), "create diffuse image");
	Check(CreateTestImage(device, imgNormal, false, 16, 16), "create normal image");
	Check(CreateTestImage(device, imgDepth, false, 16, 16), "create depth image");
	Check(CreateTestImage(device, imgSpec, false, 16, 16), "create specular image");
	Check(CreateTestImage(device, imgAccum, false, 16, 16), "create accumulation image");
	Check(CreateTestImage(device, imgFalloff, true, 256, 1), "create falloff LUT image");

	ClearTestImage(device, imgDiffuse, 0.5f, 0.5f, 0.5f, 1.0f);
	ClearTestImage(device, imgNormal, 0.5f, 1.0f, 0.5f, 1.0f);	//world normal (0,1,0)
	ClearTestImage(device, imgDepth, 127.0f/255.0f, 127.0f/255.0f, 0.5f, 1.0f);
	ClearTestImage(device, imgSpec, 0.0f, 0.0f, 0.0f, 1.0f);
	ClearTestImage(device, imgAccum, 0.1f, 0.2f, 0.3f, 1.0f);
	ClearTestImage(device, imgFalloff, 1.0f, 1.0f, 1.0f, 1.0f);

	VkSampler sampler = VK_NULL_HANDLE;
	{
		VkSamplerCreateInfo samplerInfo = {};
		samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.maxLod = 0.0f;
		Check(vkCreateSampler(device.GetDevice(), &samplerInfo, NULL, &sampler)==VK_SUCCESS, "create falloff sampler");
	}

	////////////////////////////
	// Frame data: camera at origin looking down -Z, linear depth 0.5 puts the center pixel at
	// world position (3.125, 3.125, -50)
	VkBuffer frameBuffer;
	void *pFrameAlloc, *pFrameData;
	Check(device.CreateMappedBuffer(sizeof(cTestFrame), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &frameBuffer, &pFrameAlloc, &pFrameData), "frame buffer");
	cTestFrame *pFrame = (cTestFrame*)pFrameData;
	memset(pFrame, 0, sizeof(cTestFrame));
	pFrame->mlScreenWidth = 16;
	pFrame->mlScreenHeight = 16;
	pFrame->mfNearPlane = 0.05f;
	pFrame->mfFarPlane = 100.0f;
	pFrame->mlLightCount = 1;
	pFrame->mvProjection[0] = 1.0f;
	pFrame->mvProjection[5] = 1.0f;
	pFrame->mvInvView[0] = 1.0f;
	pFrame->mvInvView[5] = 1.0f;
	pFrame->mvInvView[10] = 1.0f;
	pFrame->mvInvView[15] = 1.0f;
	pFrame->mvCameraPos[0] = 0.0f;
	pFrame->mvCameraPos[1] = 0.0f;
	pFrame->mvCameraPos[2] = 0.0f;
	pFrame->mvCameraPos[3] = 1.0f;
	VkDescriptorBufferInfo frameInfo = { frameBuffer, 0, sizeof(cTestFrame) };

	////////////////////////////
	// One handled point light straight above the center pixel
	const VkDeviceSize lLightBytes = sizeof(float) * 20;
	VkBuffer lightBuffer;
	void *pLightAlloc, *pLightData;
	Check(device.CreateMappedBuffer(lLightBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &lightBuffer, &pLightAlloc, &pLightData), "light buffer");
	float *pLight = (float*)pLightData;
	memset(pLight, 0, (size_t)lLightBytes);
	pLight[0] = 3.125f; pLight[1] = 8.0f; pLight[2] = -50.0f; pLight[3] = 15.0f;	//posRadius
	pLight[8] = 1.0f; pLight[9] = 1.0f; pLight[10] = 1.0f; pLight[11] = 0.0f;		//diffuse rgb, alpha 0 (no specular)
	pLight[12] = 0.0f; pLight[13] = 0.0f; pLight[14] = 0.0f; pLight[15] = 1.0f;	//params: point, handled direct shadow
	VkDescriptorBufferInfo lightInfo = { lightBuffer, 0, lLightBytes };

	////////////////////////////
	// Pipeline
	cVulkanCompute direct;
	cVulkanComputeBinding bindings[9] = {
		cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
		cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
		cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
		cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
		cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
		cVulkanComputeBinding(7, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
		cVulkanComputeBinding(8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
	};
	Check(direct.Create(&device, &compiler, gpLightingDirectPointShadows, "PointShadowTestDirect", bindings, 9, 0),
			"create direct point shadow pipeline");

	VkBuffer readbackBuffer;
	void *pReadbackAlloc, *pReadbackData;
	Check(device.CreateMappedBuffer(16 * 16 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, &readbackBuffer, &pReadbackAlloc, &pReadbackData),
			"create readback buffer");

	VkDescriptorImageInfo imageInfos[5] = {};
	imageInfos[0].imageView = imgDiffuse.mView;
	imageInfos[1].imageView = imgNormal.mView;
	imageInfos[2].imageView = imgDepth.mView;
	imageInfos[3].imageView = imgSpec.mView;
	imageInfos[4].imageView = imgAccum.mView;
	for(int i=0; i<5; ++i) imageInfos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

	VkDescriptorImageInfo falloffInfo = {};
	falloffInfo.sampler = sampler;
	falloffInfo.imageView = imgFalloff.mView;
	falloffInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

	auto DispatchShadowPass = [&]()
	{
		VkAccelerationStructureKHR tlas = accel.GetHandle();
		VkWriteDescriptorSetAccelerationStructureKHR asWrite = {};
		asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
		asWrite.accelerationStructureCount = 1;
		asWrite.pAccelerationStructures = &tlas;
		VkDescriptorBufferInfo bufs[2] = { frameInfo, lightInfo };
		VkWriteDescriptorSet writes[9] = {};
		for(int i=0; i<9; ++i)
		{
			writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[i].dstBinding = (unsigned int)i;
			writes[i].descriptorCount = 1;
		}
		writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[0].pBufferInfo = &bufs[0];
		writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[1].pBufferInfo = &bufs[1];
		for(int i=0; i<5; ++i)
		{
			writes[2 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			writes[2 + i].pImageInfo = &imageInfos[i];
		}
		writes[7].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
		writes[7].pNext = &asWrite;
		writes[8].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[8].pImageInfo = &falloffInfo;

		VkCommandBuffer cmd = device.BeginFrame();
		direct.Dispatch(cmd, writes, 9, NULL, 0, 2, 2, 1);
		cVulkanDevice::AddFullBarrier(cmd);

		VkBufferImageCopy copyRegion = {};
		copyRegion.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		copyRegion.imageSubresource.layerCount = 1;
		copyRegion.imageExtent.width = 16;
		copyRegion.imageExtent.height = 16;
		copyRegion.imageExtent.depth = 1;
		vkCmdCopyImageToBuffer(cmd, imgAccum.mImage, VK_IMAGE_LAYOUT_GENERAL, readbackBuffer, 1, &copyRegion);
		device.EndFrame();
		device.WaitIdle();
		vmaInvalidateAllocation(device.GetAllocator(), (VmaAllocation)pReadbackAlloc, 0, VK_WHOLE_SIZE);
	};

	int lCenter = (8*16 + 8)*4;

	//1) No occluder: the point light contributes (albedo 0.5 * light (1,1,1) added to the accum)
	DispatchShadowPass();
	unsigned char *pPixels = (unsigned char*)pReadbackData;
	float fR = pPixels[lCenter+0]/255.0f;
	float fG = pPixels[lCenter+1]/255.0f;
	float fB = pPixels[lCenter+2]/255.0f;
	printf("Center accum unshadowed: %.3f %.3f %.3f\n", fR, fG, fB);
	Check(fabsf(fR - 0.6f) < 0.025f && fabsf(fG - 0.7f) < 0.025f && fabsf(fB - 0.8f) < 0.025f,
			"point light adds its direct contribution");

	//2) Add a dynamic occluder between the pixel and the light
	Check(accel.UpdateDynamic(&device, blockerBvh.GetTriangles(), blockerBvh.GetTriangleCount()), "add dynamic occluder");
	ClearTestImage(device, imgAccum, 0.1f, 0.2f, 0.3f, 1.0f);
	DispatchShadowPass();
	pPixels = (unsigned char*)pReadbackData;
	printf("Center accum shadowed: %.3f %.3f %.3f\n", pPixels[lCenter+0]/255.0f, pPixels[lCenter+1]/255.0f, pPixels[lCenter+2]/255.0f);
	Check(abs((int)pPixels[lCenter+0] - 26) <= 1 && abs((int)pPixels[lCenter+1] - 51) <= 1 && abs((int)pPixels[lCenter+2] - 77) <= 1,
			"ray traced point light shadow blocks the contribution");

	//3) Remove the occluder: the contribution returns
	Check(accel.UpdateDynamic(&device, NULL, 0), "remove dynamic occluder");
	ClearTestImage(device, imgAccum, 0.1f, 0.2f, 0.3f, 1.0f);
	DispatchShadowPass();
	pPixels = (unsigned char*)pReadbackData;
	fR = pPixels[lCenter+0]/255.0f;
	fG = pPixels[lCenter+1]/255.0f;
	fB = pPixels[lCenter+2]/255.0f;
	Check(fabsf(fR - 0.6f) < 0.025f && fabsf(fG - 0.7f) < 0.025f && fabsf(fB - 0.8f) < 0.025f,
			"point light returns after removing the occluder");

	direct.Destroy();
	accel.Destroy();
	if(sampler) vkDestroySampler(device.GetDevice(), sampler, NULL);
	device.DestroyBuffer(readbackBuffer, pReadbackAlloc);
	device.DestroyBuffer(lightBuffer, pLightAlloc);
	device.DestroyBuffer(frameBuffer, pFrameAlloc);
	DestroyTestImage(device, imgDiffuse);
	DestroyTestImage(device, imgNormal);
	DestroyTestImage(device, imgDepth);
	DestroyTestImage(device, imgSpec);
	DestroyTestImage(device, imgAccum);
	DestroyTestImage(device, imgFalloff);

	int lValidationErrors = device.GetValidationErrorCount();
	device.Destroy();

	printf("Validation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");
	printf(glFailures==0 ? "ALL PASSED\n" : "%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
