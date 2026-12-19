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

//Milestone 3 test: irradiance probe update (software BVH and hardware ray query) and the
//screen-space gather into an accumulation RGBA8 image. Offscreen, no window.

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanShaderCompiler.h"
#include "impl/vulkan/VulkanCompute.h"
#include "impl/vulkan/VulkanBvh.h"
#include "impl/vulkan/VulkanRayTracing.h"
#include "impl/vulkan/VulkanLighting.h"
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

static const float kfProbeSpacing = 1.5f;
static const int klGridX = cVulkanLighting::klProbeGridX;
static const int klGridY = cVulkanLighting::klProbeGridY;
static const int klGridZ = cVulkanLighting::klProbeGridZ;
static const int klProbeCount = cVulkanLighting::klProbeCount;

class cTestProbe
{
public:
	float mvC0[4];
	float mvC1X[4];
	float mvC1Y[4];
	float mvC1Z[4];
};

class cTestGiPush
{
public:
	int mvBaseCell[4];
	float mfSpacing;
	float mfDimX;
	float mfDimY;
	float mfDimZ;
	float mfRayCount;
	float mfUpdateStride;
	float mfUpdateOffset;
	float mfGiIntensity;
	int mvCounts[4];
};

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

static const int klTestLightFloats = 20;

static cVulkanBvhTriangle MakeTri(float x0,float y0,float z0, float x1,float y1,float z1, float x2,float y2,float z2)
{
	cVulkanBvhTriangle t;
	memset(&t, 0, sizeof(t));
	t.mvP0[0]=x0; t.mvP0[1]=y0; t.mvP0[2]=z0; t.mvP0[3]=0.8f;
	t.mvP1[0]=x1; t.mvP1[1]=y1; t.mvP1[2]=z1; t.mvP1[3]=0.8f;
	t.mvP2[0]=x2; t.mvP2[1]=y2; t.mvP2[2]=z2; t.mvP2[3]=0.8f;
	return t;
}

class cTestImage
{
public:
	VkImage mImage;
	VmaAllocation mAlloc;
	VkImageView mView;
	int mlWidth;
	int mlHeight;
};

static bool CreateTestImage(cVulkanDevice &device, cTestImage &img, int w, int h)
{
	VkImageCreateInfo imageInfo = {};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = VK_IMAGE_TYPE_2D;
	imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
	imageInfo.extent.width = w;
	imageInfo.extent.height = h;
	imageInfo.extent.depth = 1;
	imageInfo.mipLevels = 1;
	imageInfo.arrayLayers = 1;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

	VmaAllocationCreateInfo allocInfo = {};
	allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if(vmaCreateImage(device.GetAllocator(), &imageInfo, &allocInfo, &img.mImage, &img.mAlloc, NULL)!=VK_SUCCESS) return false;

	VkImageViewCreateInfo viewInfo = {};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = img.mImage;
	viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
	viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
	viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	viewInfo.subresourceRange.levelCount = 1;
	viewInfo.subresourceRange.layerCount = 1;
	if(vkCreateImageView(device.GetDevice(), &viewInfo, NULL, &img.mView)!=VK_SUCCESS) return false;

	img.mlWidth = w;
	img.mlHeight = h;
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

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_gi_test.log"));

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

	cVulkanShaderCompiler compiler;

	////////////////////////////
	// Scene: floor at y=0
	std::vector<cVulkanBvhTriangle> vTriangles;
	vTriangles.push_back(MakeTri(-10,0,-10, 10,0,-10, 10,0,10));
	vTriangles.push_back(MakeTri(-10,0,-10, 10,0,10, -10,0,10));

	cVulkanBvh bvh;
	Check(bvh.Build(&vTriangles[0], (int)vTriangles.size()), "build floor BVH");

	const VkDeviceSize lNodeBytes = (VkDeviceSize)bvh.GetNodeCount() * sizeof(cVulkanBvhNode);
	const VkDeviceSize lTriBytes = (VkDeviceSize)bvh.GetTriangleCount() * sizeof(cVulkanBvhTriangle);
	VkBuffer nodeBuffer, triBuffer;
	void *pNodeAlloc, *pTriAlloc, *pNodeData, *pTriData;
	Check(device.CreateMappedBuffer(lNodeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &nodeBuffer, &pNodeAlloc, &pNodeData), "node buffer");
	Check(device.CreateMappedBuffer(lTriBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &triBuffer, &pTriAlloc, &pTriData), "triangle buffer");
	memcpy(pNodeData, bvh.GetNodes(), (size_t)lNodeBytes);
	memcpy(pTriData, bvh.GetTriangles(), (size_t)lTriBytes);

	////////////////////////////
	// One point light and frame data
	const VkDeviceSize lLightBytes = sizeof(float) * klTestLightFloats;
	VkBuffer lightBuffer;
	void *pLightAlloc, *pLightData;
	Check(device.CreateMappedBuffer(lLightBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &lightBuffer, &pLightAlloc, &pLightData), "light buffer");
	memset(pLightData, 0, (size_t)lLightBytes);
	float *pLight = (float*)pLightData;
	pLight[0] = 0.0f; pLight[1] = 3.0f; pLight[2] = 0.0f; pLight[3] = 10.0f;		//posRadius
	pLight[12] = 0.0f; pLight[13] = 0.0f; pLight[14] = 1.0f;					//params: point light
	pLight[8] = 1.0f; pLight[9] = 0.5f; pLight[10] = 0.25f; pLight[11] = 1.0f;	//diffuse

	VkBuffer frameBuffer;
	void *pFrameAlloc, *pFrameData;
	Check(device.CreateMappedBuffer(sizeof(cTestFrame), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, false,
									&frameBuffer, &pFrameAlloc, &pFrameData), "frame buffer");
	cTestFrame *pFrame = (cTestFrame*)pFrameData;
	memset(pFrame, 0, sizeof(cTestFrame));
	pFrame->mlLightCount = 1;
	pFrame->mlScreenWidth = 16;
	pFrame->mlScreenHeight = 16;
	pFrame->mfNearPlane = 0.05f;
	pFrame->mfFarPlane = 100.0f;

	VkBuffer probeBuffer;
	void *pProbeAlloc, *pProbeData;
	Check(device.CreateMappedBuffer((VkDeviceSize)klProbeCount * sizeof(cTestProbe), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true,
									&probeBuffer, &pProbeAlloc, &pProbeData), "probe buffer");
	cTestProbe *pProbes = (cTestProbe*)pProbeData;

	VkDescriptorBufferInfo nodeInfo = { nodeBuffer, 0, lNodeBytes };
	VkDescriptorBufferInfo triInfo = { triBuffer, 0, lTriBytes };
	VkDescriptorBufferInfo lightInfo = { lightBuffer, 0, lLightBytes };
	VkDescriptorBufferInfo frameInfo = { frameBuffer, 0, sizeof(cTestFrame) };
	VkDescriptorBufferInfo probeInfo = { probeBuffer, 0, (VkDeviceSize)klProbeCount * sizeof(cTestProbe) };

	//Probe grid covering the floor area around the origin
	cTestGiPush push;
	push.mvBaseCell[0] = -4;
	push.mvBaseCell[1] = -2;
	push.mvBaseCell[2] = -4;
	push.mvBaseCell[3] = 0;
	push.mfSpacing = kfProbeSpacing;
	push.mfDimX = (float)klGridX;
	push.mfDimY = (float)klGridY;
	push.mfDimZ = (float)klGridZ;
	push.mfRayCount = 8.0f;
	push.mfUpdateStride = 1.0f;
	push.mfUpdateOffset = 0.0f;
	push.mfGiIntensity = 1.0f;
	push.mvCounts[0] = 0;
	push.mvCounts[1] = 0;
	push.mvCounts[2] = 0;
	push.mvCounts[3] = 0;

	////////////////////////////
	// Dynamic ceiling geometry at y=8 (2 triangles)
	std::vector<cVulkanBvhTriangle> vDynTriangles;
	vDynTriangles.push_back(MakeTri(-5,8,-5, 5,8,-5, 5,8,5));
	vDynTriangles.push_back(MakeTri(-5,8,-5, 5,8,5, -5,8,5));
	cVulkanBvh dynBvh;
	Check(dynBvh.Build(&vDynTriangles[0], (int)vDynTriangles.size()), "build dynamic ceiling BVH");
	const VkDeviceSize lDynNodeBytes = (VkDeviceSize)dynBvh.GetNodeCount() * sizeof(cVulkanBvhNode);
	const VkDeviceSize lDynTriBytes = (VkDeviceSize)dynBvh.GetTriangleCount() * sizeof(cVulkanBvhTriangle);
	VkBuffer nodeBufferDyn, triBufferDyn;
	void *pNodeAllocDyn, *pTriAllocDyn, *pNodeDataDyn, *pTriDataDyn;
	Check(device.CreateMappedBuffer(lDynNodeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &nodeBufferDyn, &pNodeAllocDyn, &pNodeDataDyn), "dynamic node buffer");
	Check(device.CreateMappedBuffer(lDynTriBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &triBufferDyn, &pTriAllocDyn, &pTriDataDyn), "dynamic triangle buffer");
	memcpy(pNodeDataDyn, dynBvh.GetNodes(), (size_t)lDynNodeBytes);
	memcpy(pTriDataDyn, dynBvh.GetTriangles(), (size_t)lDynTriBytes);
	VkDescriptorBufferInfo nodeInfoDyn = { nodeBufferDyn, 0, lDynNodeBytes };
	VkDescriptorBufferInfo triInfoDyn = { triBufferDyn, 0, lDynTriBytes };

	////////////////////////////
	// Software probe update
	cVulkanCompute probeSoftware;
	cVulkanComputeBinding softwareBindings[7] = {
		cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
	};
	Check(probeSoftware.Create(&device, &compiler, gpLightingProbeSoftware, "GiTestProbeSoftware", softwareBindings, 7, sizeof(cTestGiPush)),
			"create software probe pipeline");

	memset(pProbeData, 0, (size_t)probeInfo.range);
	VkCommandBuffer cmd = device.BeginFrame();
	VkDescriptorBufferInfo swInfos[7] = { lightInfo, frameInfo, nodeInfo, triInfo, nodeInfo, triInfo, probeInfo };
	Check(probeSoftware.DispatchBuffers(cmd, swInfos, 7, &push, sizeof(push), (unsigned int)((klProbeCount + 63) / 64), 1, 1),
			"dispatch software probe update");
	cVulkanDevice::AddFullBarrier(cmd);
	device.EndFrame();
	device.WaitIdle();

	vmaInvalidateAllocation(device.GetAllocator(), (VmaAllocation)pProbeAlloc, 0, VK_WHOLE_SIZE);

	auto ProbeIndex = [](int x, int y, int z){ return x + klGridX * (y + klGridY * z); };
	//Probe cell (0,4,0) -> world (0.75, 6.75, 0.75)
	int lIdxAbove = ProbeIndex(4, 6, 4);
	Check(pProbes[lIdxAbove].mvC0[0] > 0.0001f, "software probe above the floor receives bounced light");
	Check(pProbes[lIdxAbove].mvC0[0] >= pProbes[lIdxAbove].mvC0[1] && pProbes[lIdxAbove].mvC0[1] >= pProbes[lIdxAbove].mvC0[2],
			"software probe keeps the light color");

	//Probe below the floor: world y = (-2 + 1 + 0.5)*1.5 = -0.75, cell (0,-1,0) -> idx (4,1,4)
	int lIdxBelow = ProbeIndex(4, 1, 4);
	Check(fabsf(pProbes[lIdxBelow].mvC0[0]) < 1e-5f && fabsf(pProbes[lIdxBelow].mvC0[1]) < 1e-5f, "software probe below the floor is dark");
	float fSoftwareStatic = pProbes[lIdxAbove].mvC0[0];

	//Software with the dynamic ceiling
	push.mvCounts[0] = dynBvh.GetTriangleCount();
	memset(pProbeData, 0, (size_t)probeInfo.range);
	cmd = device.BeginFrame();
	VkDescriptorBufferInfo swInfosDyn[7] = { lightInfo, frameInfo, nodeInfo, triInfo, nodeInfoDyn, triInfoDyn, probeInfo };
	Check(probeSoftware.DispatchBuffers(cmd, swInfosDyn, 7, &push, sizeof(push), (unsigned int)((klProbeCount + 63) / 64), 1, 1),
			"dispatch software probe update with dynamic geometry");
	cVulkanDevice::AddFullBarrier(cmd);
	device.EndFrame();
	device.WaitIdle();
	vmaInvalidateAllocation(device.GetAllocator(), (VmaAllocation)pProbeAlloc, 0, VK_WHOLE_SIZE);

	Check(pProbes[lIdxAbove].mvC0[0] > fSoftwareStatic + 1e-4f, "software dynamic ceiling brightens the probe");
	Check(fabsf(pProbes[lIdxBelow].mvC0[0]) < 1e-5f, "software dynamic geometry leaves probe below floor dark");
	float fSoftwareDyn = pProbes[lIdxAbove].mvC0[0];

	////////////////////////////
	// Hardware ray query probe update
	if(device.GetRayQuerySupported())
	{
		cVulkanAccelStructure accel;
		Check(accel.Create(&device, bvh.GetTriangles(), bvh.GetTriangleCount()), "create floor acceleration structure");

		cVulkanCompute probeHardware;
		cVulkanComputeBinding hwBindings[6] = {
			cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
			cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
		};
		Check(probeHardware.Create(&device, &compiler, gpLightingProbeHardware, "GiTestProbeHardware", hwBindings, 6, sizeof(cTestGiPush)),
				"create hardware probe pipeline");

		auto DispatchHardware = [&](VkBuffer aDynTriBuffer, VkDeviceSize aDynTriBytes)
		{
			VkAccelerationStructureKHR tlas = accel.GetHandle();
			VkWriteDescriptorSetAccelerationStructureKHR asWrite = {};
			asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
			asWrite.accelerationStructureCount = 1;
			asWrite.pAccelerationStructures = &tlas;
			VkDescriptorBufferInfo dynInfo = { aDynTriBuffer, 0, aDynTriBytes };
			VkDescriptorBufferInfo hwInfos[6] = { lightInfo, frameInfo, triInfo, triInfo, dynInfo, probeInfo };
			VkWriteDescriptorSet writes[6] = {};
			for(int i=0; i<6; ++i)
			{
				writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[i].dstBinding = (unsigned int)i;
				writes[i].descriptorCount = 1;
				writes[i].descriptorType = i==3 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				if(i==3) writes[i].pNext = &asWrite; else writes[i].pBufferInfo = &hwInfos[i];
			}
			VkCommandBuffer hwCmd = device.BeginFrame();
			probeHardware.Dispatch(hwCmd, writes, 6, &push, sizeof(push), (unsigned int)((klProbeCount + 63) / 64), 1, 1);
			cVulkanDevice::AddFullBarrier(hwCmd);
			device.EndFrame();
			device.WaitIdle();
			vmaInvalidateAllocation(device.GetAllocator(), (VmaAllocation)pProbeAlloc, 0, VK_WHOLE_SIZE);
		};

		//Static only
		push.mvCounts[0] = 0;
		memset(pProbeData, 0, (size_t)probeInfo.range);
		DispatchHardware(triBuffer, lTriBytes);
		Check(pProbes[lIdxAbove].mvC0[0] > 0.0001f, "hardware probe above the floor receives bounced light");
		Check(fabsf(pProbes[lIdxBelow].mvC0[0]) < 1e-5f, "hardware probe below the floor is dark");
		bool bMatchStatic = true;
		for(int i=0; i<3; ++i)
		{
			float fA = pProbes[lIdxAbove].mvC0[i];
			if(fabsf(fA - 0.0f) > 1.0f) bMatchStatic = false;
		}
		Check(bMatchStatic && fabsf(pProbes[lIdxAbove].mvC0[0] - fSoftwareStatic) <= 0.02f * (1.0f + fabsf(fSoftwareStatic)),
				"hardware and software static probes agree");

		//Add the dynamic ceiling to the TLAS
		Check(accel.UpdateDynamic(&device, dynBvh.GetTriangles(), dynBvh.GetTriangleCount()), "update dynamic acceleration structure");
		push.mvCounts[0] = dynBvh.GetTriangleCount();
		memset(pProbeData, 0, (size_t)probeInfo.range);
		DispatchHardware(triBufferDyn, lDynTriBytes);
		Check(pProbes[lIdxAbove].mvC0[0] > fSoftwareStatic + 1e-4f, "hardware dynamic ceiling brightens the probe");
		Check(fabsf(pProbes[lIdxAbove].mvC0[0] - fSoftwareDyn) <= 0.02f * (1.0f + fabsf(fSoftwareDyn)),
				"hardware and software dynamic probes agree");

		//Remove the dynamic geometry again, back to the static-only TLAS
		Check(accel.UpdateDynamic(&device, NULL, 0), "clear dynamic acceleration structure");
		push.mvCounts[0] = 0;
		memset(pProbeData, 0, (size_t)probeInfo.range);
		DispatchHardware(triBuffer, lTriBytes);
		Check(fabsf(pProbes[lIdxAbove].mvC0[0] - fSoftwareStatic) <= 0.02f * (1.0f + fabsf(fSoftwareStatic)),
				"hardware probe returns to the static result after clearing dynamic geometry");

		probeHardware.Destroy();
		accel.Destroy();
	}
	else
	{
		printf("Ray query not supported, hardware probe path skipped\n");
	}

	probeSoftware.Destroy();

	////////////////////////////
	// Gather test with synthetic G-buffer images
	cTestImage imgDiffuse, imgNormal, imgDepth, imgAccum;
	Check(CreateTestImage(device, imgDiffuse, 16, 16), "create diffuse image");
	Check(CreateTestImage(device, imgNormal, 16, 16), "create normal image");
	Check(CreateTestImage(device, imgDepth, 16, 16), "create depth image");
	Check(CreateTestImage(device, imgAccum, 16, 16), "create accumulation image");

	ClearTestImage(device, imgDiffuse, 0.5f, 0.5f, 0.5f, 1.0f);
	ClearTestImage(device, imgNormal, 0.5f, 0.5f, 1.0f, 1.0f);
	//Packed linear depth 0.5: (127/255, 127/255, 0.5)
	ClearTestImage(device, imgDepth, 127.0f/255.0f, 127.0f/255.0f, 0.5f, 1.0f);
	ClearTestImage(device, imgAccum, 0.1f, 0.2f, 0.3f, 1.0f);

	//Constant probe field: c0 = (0.5,0.5,0.5), L1 = 0
	for(int i=0; i<klProbeCount; ++i)
	{
		memset(&pProbes[i], 0, sizeof(cTestProbe));
		pProbes[i].mvC0[0] = 0.5f;
		pProbes[i].mvC0[1] = 0.5f;
		pProbes[i].mvC0[2] = 0.5f;
		pProbes[i].mvC0[3] = 1.0f;
	}

	memset(pFrame, 0, sizeof(cTestFrame));
	pFrame->mlScreenWidth = 16;
	pFrame->mlScreenHeight = 16;
	pFrame->mfNearPlane = 0.05f;
	pFrame->mfFarPlane = 100.0f;
	pFrame->mvProjection[0] = 1.0f;
	pFrame->mvProjection[5] = 1.0f;
	pFrame->mvInvView[0] = 1.0f;
	pFrame->mvInvView[5] = 1.0f;
	pFrame->mvInvView[10] = 1.0f;
	pFrame->mvInvView[15] = 1.0f;

	//Grid covering the center pixel world position (3.125, 3.125, -50)
	cTestGiPush gatherPush = push;
	gatherPush.mvBaseCell[0] = -4;
	gatherPush.mvBaseCell[1] = -4;
	gatherPush.mvBaseCell[2] = -40;

	cVulkanCompute gather;
	cVulkanComputeBinding gatherBindings[6] = {
		cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
		cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
		cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
		cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
	};
	Check(gather.Create(&device, &compiler, gpLightingGather, "GiTestGather", gatherBindings, 6, sizeof(cTestGiPush)),
			"create gather pipeline");

	VkBuffer readbackBuffer;
	void *pReadbackAlloc, *pReadbackData;
	VkDeviceSize lReadbackBytes = 16 * 16 * 4;
	Check(device.CreateMappedBuffer(lReadbackBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, &readbackBuffer, &pReadbackAlloc, &pReadbackData),
			"create readback buffer");

	VkDescriptorImageInfo imageInfos[4] = {};
	imageInfos[0].imageView = imgDiffuse.mView; imageInfos[1].imageView = imgNormal.mView;
	imageInfos[2].imageView = imgDepth.mView; imageInfos[3].imageView = imgAccum.mView;
	for(int i=0; i<4; ++i) imageInfos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

	VkDescriptorBufferInfo gatherBufs[2] = { frameInfo, probeInfo };
	VkWriteDescriptorSet writes[6] = {};
	for(int i=0; i<6; ++i)
	{
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstBinding = (unsigned int)i;
		writes[i].descriptorCount = 1;
	}
	writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[0].pBufferInfo = &gatherBufs[0];
	writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[1].pBufferInfo = &gatherBufs[1];
	for(int i=0; i<4; ++i)
	{
		writes[2+i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		writes[2+i].pImageInfo = &imageInfos[i];
	}

	cmd = device.BeginFrame();
	Check(gather.Dispatch(cmd, writes, 6, &gatherPush, sizeof(gatherPush), 2, 2, 1), "dispatch gather");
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

	unsigned char *pPixels = (unsigned char*)pReadbackData;
	//Center pixel (8,8): expected indirect = albedo(0.5) * 0.886227*0.5 / pi = 0.07052
	int lCenter = (8*16 + 8)*4;
	float fR = pPixels[lCenter+0]/255.0f;
	float fG = pPixels[lCenter+1]/255.0f;
	float fB = pPixels[lCenter+2]/255.0f;
	printf("Center accum: %.3f %.3f %.3f\n", fR, fG, fB);
	Check(fabsf(fR - (0.1f + 0.07052f)) < 0.02f, "gather adds indirect red to accumulation");
	Check(fabsf(fG - (0.2f + 0.07052f)) < 0.02f, "gather adds indirect green to accumulation");
	Check(fabsf(fB - (0.3f + 0.07052f)) < 0.02f, "gather adds indirect blue to accumulation");

	//Corner pixel (0,0): outside the probe grid, accumulation must stay at the clear value
	int lCorner = 0;
	Check(abs((int)pPixels[lCorner+0] - 26) <= 1 && abs((int)pPixels[lCorner+1] - 51) <= 1 && abs((int)pPixels[lCorner+2] - 77) <= 1,
			"gather leaves pixels outside the probe grid unchanged");

	gather.Destroy();
	device.DestroyBuffer(readbackBuffer, pReadbackAlloc);
	DestroyTestImage(device, imgDiffuse);
	DestroyTestImage(device, imgNormal);
	DestroyTestImage(device, imgDepth);
	DestroyTestImage(device, imgAccum);

	device.DestroyBuffer(probeBuffer, pProbeAlloc);
	device.DestroyBuffer(frameBuffer, pFrameAlloc);
	device.DestroyBuffer(lightBuffer, pLightAlloc);
	device.DestroyBuffer(nodeBuffer, pNodeAlloc);
	device.DestroyBuffer(triBuffer, pTriAlloc);
	device.DestroyBuffer(nodeBufferDyn, pNodeAllocDyn);
	device.DestroyBuffer(triBufferDyn, pTriAllocDyn);

	int lValidationErrors = device.GetValidationErrorCount();
	device.Destroy();

	printf("Validation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");
	printf(glFailures==0 ? "ALL PASSED\n" : "%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
