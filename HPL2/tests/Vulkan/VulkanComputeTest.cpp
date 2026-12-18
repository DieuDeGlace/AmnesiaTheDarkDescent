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

//Milestone 1 lighting groundwork test: compute pipeline, storage buffer dispatch and
//optional ray query capability reporting. Offscreen, no window.
//Run with no arguments. Exit code 0 = pass.

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanShaderCompiler.h"
#include "impl/vulkan/VulkanCompute.h"

#include "system/LowLevelSystem.h"

#include <vma/vk_mem_alloc.h>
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

static const char *gpComputeSource =
"#version 450\n"
"layout(local_size_x = 64) in;\n"
"layout(set = 0, binding = 0) readonly buffer InData { float v[]; } inData;\n"
"layout(set = 0, binding = 1) writeonly buffer OutData { float v[]; } outData;\n"
"layout(push_constant) uniform Push { float add; } pc;\n"
"void main()\n"
"{\n"
"	uint i = gl_GlobalInvocationID.x;\n"
"	outData.v[i] = inData.v[i] * 2.0 + pc.add;\n"
"}\n";

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_compute_test.log"));

	cVulkanDevice device;
	cVulkanDeviceSettings settings;
	settings.mbValidation = true;

	if(device.Init(settings)==false)
	{
		printf("FAIL device init\n");
		return 1;
	}
	printf("Device: %s\n", device.GetProperties().deviceName);
	printf("Ray query: %s, buffer device address: %s\n",
			device.GetRayQuerySupported() ? "yes" : "no",
			device.GetBufferDeviceAddressSupported() ? "yes" : "no");

	const unsigned int lCount = 64;
	const VkDeviceSize lBytes = lCount * sizeof(float);

	////////////////////////////
	// Buffers
	VkBuffer inputBuffer = VK_NULL_HANDLE, outputBuffer = VK_NULL_HANDLE;
	void *pInputAlloc = NULL, *pOutputAlloc = NULL;
	void *pInputData = NULL, *pOutputData = NULL;
	VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

	Check(device.CreateMappedBuffer(lBytes, usage, false, &inputBuffer, &pInputAlloc, &pInputData), "create input buffer");
	Check(device.CreateMappedBuffer(lBytes, usage, true, &outputBuffer, &pOutputAlloc, &pOutputData), "create output buffer");

	float *pIn = (float*)pInputData;
	float *pOut = (float*)pOutputData;
	for(unsigned int i=0; i<lCount; ++i)
	{
		pIn[i] = (float)i;
		pOut[i] = -1.0f;
	}

	////////////////////////////
	// Compute pipeline
	cVulkanShaderCompiler compiler;
	cVulkanCompute compute;
	cVulkanComputeBinding bindings[2] = {
		cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
	};
	float fAdd = 5.0f;
	Check(compute.Create(&device, &compiler, gpComputeSource, "VulkanComputeTest", bindings, 2, sizeof(float)),
			"create compute pipeline");

	VkDescriptorBufferInfo infos[2] = {};
	infos[0].buffer = inputBuffer;
	infos[0].offset = 0;
	infos[0].range = lBytes;
	infos[1].buffer = outputBuffer;
	infos[1].offset = 0;
	infos[1].range = lBytes;

	VkCommandBuffer cmd = device.BeginFrame();
	Check(compute.DispatchBuffers(cmd, infos, 2, &fAdd, sizeof(float), 1, 1, 1), "dispatch");
	cVulkanDevice::AddFullBarrier(cmd);
	device.EndFrame();
	device.WaitIdle();

	////////////////////////////
	// Verify
	vmaInvalidateAllocation(device.GetAllocator(), (VmaAllocation)pOutputAlloc, 0, VK_WHOLE_SIZE);
	bool bAllOk = true;
	for(unsigned int i=0; i<lCount; ++i)
	{
		float fExpected = (float)i * 2.0f + fAdd;
		if(pOut[i] < fExpected - 0.01f || pOut[i] > fExpected + 0.01f)
		{
			if(bAllOk) printf("Mismatch at %u: got %f expected %f\n", i, pOut[i], fExpected);
			bAllOk = false;
		}
	}
	Check(bAllOk, "compute output matches");

	compute.Destroy();
	device.DestroyBuffer(inputBuffer, pInputAlloc);
	device.DestroyBuffer(outputBuffer, pOutputAlloc);

	int lValidationErrors = device.GetValidationErrorCount();
	device.Destroy();

	printf("Validation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");

	printf(glFailures==0 ? "ALL PASSED\n" : "%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
