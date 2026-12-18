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

//Milestone 2 test: static BVH builder, CPU reference trace, software traversal compute shader
//and, when the device supports it, hardware ray query on the same scene.
//Offscreen, no window. Run with no arguments. Exit code 0 = pass.

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanShaderCompiler.h"
#include "impl/vulkan/VulkanCompute.h"
#include "impl/vulkan/VulkanBvh.h"
#include "impl/vulkan/VulkanRayTracing.h"

#include "system/LowLevelSystem.h"

#include <vma/vk_mem_alloc.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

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

struct cTestRay
{
	float mvOrigin[4];	//xyz, w tmax
	float mvDir[4];		//xyz, w unused
};

struct cTestHit
{
	float mfT;			//-1 miss
	int mlTriangle;
	float mfPad[2];
};

static cVulkanBvhTriangle MakeTriangle(float x0, float y0, float z0,
										float x1, float y1, float z1,
										float x2, float y2, float z2)
{
	cVulkanBvhTriangle tri;
	memset(&tri, 0, sizeof(tri));
	tri.mvP0[0] = x0; tri.mvP0[1] = y0; tri.mvP0[2] = z0;
	tri.mvP1[0] = x1; tri.mvP1[1] = y1; tri.mvP1[2] = z1;
	tri.mvP2[0] = x2; tri.mvP2[1] = y2; tri.mvP2[2] = z2;
	return tri;
}

static void BuildScene(std::vector<cVulkanBvhTriangle> &avTriangles)
{
	avTriangles.clear();

	//Floor grid at y=0, 8x8 cells (128 triangles)
	const float fMin = -10.0f, fMax = 10.0f;
	const int lCells = 8;
	for(int z=0; z<lCells; ++z)
	{
		for(int x=0; x<lCells; ++x)
		{
			float x0 = fMin + (fMax - fMin) * (float)x / (float)lCells;
			float x1 = fMin + (fMax - fMin) * (float)(x + 1) / (float)lCells;
			float z0 = fMin + (fMax - fMin) * (float)z / (float)lCells;
			float z1 = fMin + (fMax - fMin) * (float)(z + 1) / (float)lCells;
			avTriangles.push_back(MakeTriangle(x0, 0, z0, x1, 0, z0, x1, 0, z1));
			avTriangles.push_back(MakeTriangle(x0, 0, z0, x1, 0, z1, x0, 0, z1));
		}
	}

	//Wall at x=2, spanning y [0,3], z [-0.5,0.5] (2 triangles)
	avTriangles.push_back(MakeTriangle(2, 0, -0.5f, 2, 0, 0.5f, 2, 3, 0.5f));
	avTriangles.push_back(MakeTriangle(2, 0, -0.5f, 2, 3, 0.5f, 2, 3, -0.5f));
}

static void BuildRays(std::vector<cTestRay> &avRays)
{
	avRays.clear();
	auto AddRay = [&](float ox, float oy, float oz, float dx, float dy, float dz, float fTMax)
	{
		float fLen = sqrtf(dx*dx + dy*dy + dz*dz);
		cTestRay ray;
		memset(&ray, 0, sizeof(ray));
		ray.mvOrigin[0] = ox; ray.mvOrigin[1] = oy; ray.mvOrigin[2] = oz; ray.mvOrigin[3] = fTMax;
		ray.mvDir[0] = dx / fLen; ray.mvDir[1] = dy / fLen; ray.mvDir[2] = dz / fLen;
		avRays.push_back(ray);
	};
	//0: straight down onto floor at t=5
	AddRay(0.3f, 5.0f, 0.2f, 0.0f, -1.0f, 0.0f, 100.0f);
	//1: straight up, miss
	AddRay(0.3f, 5.0f, 0.2f, 0.0f, 1.0f, 0.0f, 100.0f);
	//2: sideways into the wall at x=2, t=1.7
	AddRay(0.3f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 100.0f);
	//3: sideways beside the wall, miss
	AddRay(0.3f, 1.0f, 5.0f, 1.0f, 0.0f, 0.0f, 100.0f);
	//4: diagonal down onto the floor, t=2*sqrt(3)
	AddRay(-3.0f, 2.0f, -3.0f, 1.0f, -1.0f, 1.0f, 100.0f);
	//5: shallow down into the wall
	AddRay(0.3f, 1.5f, 0.0f, 1.0f, -0.1f, 0.0f, 100.0f);
	//6: downward ray too short to reach the floor, miss
	AddRay(0.3f, 5.0f, 0.2f, 0.0f, -1.0f, 0.0f, 4.0f);
	//7: diagonal up, miss
	AddRay(-1.0f, 1.0f, -1.0f, 0.5f, 1.0f, 0.2f, 100.0f);
}

static const char *gpSoftwareTraceSource =
"#version 450\n"
"layout(local_size_x = 1) in;\n"
"struct Ray { vec4 originTMax; vec4 dir; };\n"
"struct Node { float mvMin[3]; int mlLeft; float mvMax[3]; int mlRight; int mlTriangleCount; int mlPad[3]; };\n"
"struct Tri { vec4 mvP0; vec4 mvP1; vec4 mvP2; };\n"
"layout(std430, set = 0, binding = 0) readonly buffer Rays { Ray rays[]; } gRays;\n"
"layout(std430, set = 0, binding = 1) writeonly buffer Hits { float hitT[]; } gHitT;\n"
"layout(std430, set = 0, binding = 2) readonly buffer Nodes { Node nodes[]; } gNodes;\n"
"layout(std430, set = 0, binding = 3) readonly buffer Tris { Tri tris[]; } gTris;\n"
"void main()\n"
"{\n"
"	uint idx = gl_GlobalInvocationID.x;\n"
"	vec3 origin = gRays.rays[idx].originTMax.xyz;\n"
"	float tmax = gRays.rays[idx].originTMax.w;\n"
"	vec3 dir = normalize(gRays.rays[idx].dir.xyz);\n"
"	vec3 invDir;\n"
"	invDir.x = abs(dir.x) > 1e-8 ? 1.0 / dir.x : (dir.x >= 0.0 ? 1e12 : -1e12);\n"
"	invDir.y = abs(dir.y) > 1e-8 ? 1.0 / dir.y : (dir.y >= 0.0 ? 1e12 : -1e12);\n"
"	invDir.z = abs(dir.z) > 1e-8 ? 1.0 / dir.z : (dir.z >= 0.0 ? 1e12 : -1e12);\n"
"	int stack[64];\n"
"	int sp = 0;\n"
"	stack[sp++] = 0;\n"
"	float bestT = tmax;\n"
"	while(sp > 0)\n"
"	{\n"
"		int nodeIdx = stack[--sp];\n"
"		Node n = gNodes.nodes[nodeIdx];\n"
"		vec3 vMin = vec3(n.mvMin[0], n.mvMin[1], n.mvMin[2]);\n"
"		vec3 vMax = vec3(n.mvMax[0], n.mvMax[1], n.mvMax[2]);\n"
"		vec3 t0 = (vMin - origin) * invDir;\n"
"		vec3 t1 = (vMax - origin) * invDir;\n"
"		vec3 tsmall = min(t0, t1);\n"
"		vec3 tbig = max(t0, t1);\n"
"		float tNear = max(max(tsmall.x, tsmall.y), max(tsmall.z, 0.0001));\n"
"		float tFar = min(min(tbig.x, tbig.y), min(tbig.z, bestT));\n"
"		if(tFar < tNear) continue;\n"
"		if(n.mlTriangleCount > 0)\n"
"		{\n"
"			for(int i = 0; i < n.mlTriangleCount; ++i)\n"
"			{\n"
"				int ti = n.mlLeft + i;\n"
"				vec3 p0 = gTris.tris[ti].mvP0.xyz;\n"
"				vec3 p1 = gTris.tris[ti].mvP1.xyz;\n"
"				vec3 p2 = gTris.tris[ti].mvP2.xyz;\n"
"				vec3 e1 = p1 - p0;\n"
"				vec3 e2 = p2 - p0;\n"
"				vec3 pv = cross(dir, e2);\n"
"				float det = dot(e1, pv);\n"
"				if(abs(det) < 1e-8) continue;\n"
"				float invDet = 1.0 / det;\n"
"				vec3 tv = origin - p0;\n"
"				float u = dot(tv, pv) * invDet;\n"
"				if(u < 0.0 || u > 1.0) continue;\n"
"				vec3 qv = cross(tv, e1);\n"
"				float v = dot(dir, qv) * invDet;\n"
"				if(v < 0.0 || u + v > 1.0) continue;\n"
"				float t = dot(e2, qv) * invDet;\n"
"				if(t > 0.0001 && t < bestT) bestT = t;\n"
"			}\n"
"		}\n"
"		else\n"
"		{\n"
"			if(sp < 62) { stack[sp++] = n.mlRight; stack[sp++] = n.mlLeft; }\n"
"		}\n"
"	}\n"
"	if(bestT >= tmax) gHitT.hitT[idx] = -1.0; else gHitT.hitT[idx] = bestT;\n"
"}\n";

static const char *gpHardwareTraceSource =
"#version 460\n"
"#extension GL_EXT_ray_query : require\n"
"layout(local_size_x = 1) in;\n"
"struct Ray { vec4 originTMax; vec4 dir; };\n"
"layout(std430, set = 0, binding = 0) readonly buffer Rays { Ray rays[]; } gRays;\n"
"layout(std430, set = 0, binding = 1) writeonly buffer Hits { float hitT[]; } gHitT;\n"
"layout(set = 0, binding = 2) uniform accelerationStructureEXT gTopLevel;\n"
"void main()\n"
"{\n"
"	uint idx = gl_GlobalInvocationID.x;\n"
"	vec3 origin = gRays.rays[idx].originTMax.xyz;\n"
"	float tmax = gRays.rays[idx].originTMax.w;\n"
"	vec3 dir = normalize(gRays.rays[idx].dir.xyz);\n"
"	rayQueryEXT rq;\n"
"	rayQueryInitializeEXT(rq, gTopLevel, gl_RayFlagsOpaqueEXT, 0xFF, origin, 0.0001, dir, tmax);\n"
"	while(rayQueryProceedEXT(rq)) {}\n"
"	float t = -1.0;\n"
"	if(rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionTriangleEXT)\n"
"		t = rayQueryGetIntersectionTEXT(rq, true);\n"
"	gHitT.hitT[idx] = t;\n"
"}\n";

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_raytrace_test.log"));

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

	////////////////////////////
	// Scene and BVH
	std::vector<cVulkanBvhTriangle> vTriangles;
	BuildScene(vTriangles);

	cVulkanBvh bvh;
	Check(bvh.Build(&vTriangles[0], (int)vTriangles.size()), "build BVH");
	Check(bvh.GetNodeCount() > 2, "BVH has internal nodes");
	Check(bvh.GetTriangleCount() == (int)vTriangles.size(), "BVH triangle count matches");

	std::vector<cTestRay> vRays;
	BuildRays(vRays);
	const int lRayCount = (int)vRays.size();

	std::vector<float> vExpectedT(lRayCount, -1.0f);
	for(int i=0; i<lRayCount; ++i)
	{
		float fT = -1.0f;
		int lTri = -1;
		if(bvh.TraceRay(vRays[i].mvOrigin, vRays[i].mvDir, vRays[i].mvOrigin[3], &fT, &lTri)) vExpectedT[i] = fT;
	}
	Check(fabsf(vExpectedT[0] - 5.0f) < 1e-3f, "CPU reference: straight down hits floor at 5");
	Check(vExpectedT[1] < 0.0f, "CPU reference: straight up misses");
	Check(fabsf(vExpectedT[2] - 1.7f) < 1e-3f, "CPU reference: sideways hits wall at 1.7");
	Check(vExpectedT[6] < 0.0f, "CPU reference: short ray misses");

	////////////////////////////
	// Buffers
	const VkDeviceSize lNodeBytes = (VkDeviceSize)bvh.GetNodeCount() * sizeof(cVulkanBvhNode);
	const VkDeviceSize lTriBytes = (VkDeviceSize)bvh.GetTriangleCount() * sizeof(cVulkanBvhTriangle);
	const VkDeviceSize lRayBytes = (VkDeviceSize)lRayCount * sizeof(cTestRay);
	const VkDeviceSize lHitBytes = (VkDeviceSize)lRayCount * sizeof(float);

	VkBuffer nodeBuffer, triBuffer, rayBuffer, hitBuffer;
	void *pNodeAlloc, *pTriAlloc, *pRayAlloc, *pHitAlloc;
	void *pNodeData, *pTriData, *pRayData, *pHitData;
	Check(device.CreateMappedBuffer(lNodeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &nodeBuffer, &pNodeAlloc, &pNodeData), "create node buffer");
	Check(device.CreateMappedBuffer(lTriBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &triBuffer, &pTriAlloc, &pTriData), "create triangle buffer");
	Check(device.CreateMappedBuffer(lRayBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &rayBuffer, &pRayAlloc, &pRayData), "create ray buffer");
	Check(device.CreateMappedBuffer(lHitBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, &hitBuffer, &pHitAlloc, &pHitData), "create hit buffer");

	memcpy(pNodeData, bvh.GetNodes(), (size_t)lNodeBytes);
	memcpy(pTriData, bvh.GetTriangles(), (size_t)lTriBytes);
	memcpy(pRayData, &vRays[0], (size_t)lRayBytes);
	memset(pHitData, 0, (size_t)lHitBytes);

	VkDescriptorBufferInfo infos[4] = {};
	infos[0].buffer = rayBuffer; infos[0].range = lRayBytes;
	infos[1].buffer = hitBuffer; infos[1].range = lHitBytes;
	infos[2].buffer = nodeBuffer; infos[2].range = lNodeBytes;
	infos[3].buffer = triBuffer; infos[3].range = lTriBytes;

	////////////////////////////
	// Software traversal
	cVulkanShaderCompiler compiler;
	cVulkanCompute softwareCompute;
	cVulkanComputeBinding softwareBindings[4] = {
		cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
		cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
	};
	Check(softwareCompute.Create(&device, &compiler, gpSoftwareTraceSource, "VulkanRayTraceTestSoftware", softwareBindings, 4, 0),
			"create software traversal pipeline");

	VkCommandBuffer cmd = device.BeginFrame();
	Check(softwareCompute.DispatchBuffers(cmd, infos, 4, NULL, 0, lRayCount, 1, 1), "dispatch software traversal");
	cVulkanDevice::AddFullBarrier(cmd);
	device.EndFrame();
	device.WaitIdle();

	vmaInvalidateAllocation(device.GetAllocator(), (VmaAllocation)pHitAlloc, 0, VK_WHOLE_SIZE);
	float *pHits = (float*)pHitData;
	bool bSoftwareOk = true;
	for(int i=0; i<lRayCount; ++i)
	{
		bool bExpHit = vExpectedT[i] >= 0.0f;
		bool bGotHit = pHits[i] >= 0.0f;
		if(bExpHit != bGotHit || (bExpHit && fabsf(vExpectedT[i] - pHits[i]) > 1e-3f))
		{
			printf("Software mismatch ray %d: expected %f got %f\n", i, vExpectedT[i], pHits[i]);
			bSoftwareOk = false;
		}
	}
	Check(bSoftwareOk, "software traversal matches CPU reference");

	////////////////////////////
	// Hardware ray query
	if(device.GetRayQuerySupported())
	{
		cVulkanAccelStructure accel;
		Check(accel.Create(&device, &vTriangles[0], (int)vTriangles.size()), "create acceleration structures");

		cVulkanCompute hardwareCompute;
		cVulkanComputeBinding hardwareBindings[3] = {
			cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
		};
		Check(hardwareCompute.Create(&device, &compiler, gpHardwareTraceSource, "VulkanRayTraceTestHardware", hardwareBindings, 3, 0),
				"create hardware ray query pipeline");

		memset(pHitData, 0, (size_t)lHitBytes);

		VkAccelerationStructureKHR tlas = accel.GetHandle();
		VkWriteDescriptorSetAccelerationStructureKHR asWrite = {};
		asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
		asWrite.accelerationStructureCount = 1;
		asWrite.pAccelerationStructures = &tlas;

		VkWriteDescriptorSet writes[3] = {};
		for(int i=0; i<3; ++i)
		{
			writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[i].dstBinding = (unsigned int)i;
			writes[i].descriptorCount = 1;
		}
		writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[0].pBufferInfo = &infos[0];
		writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[1].pBufferInfo = &infos[1];
		writes[2].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
		writes[2].pNext = &asWrite;

		cmd = device.BeginFrame();
		Check(hardwareCompute.Dispatch(cmd, writes, 3, NULL, 0, lRayCount, 1, 1), "dispatch hardware ray query");
		cVulkanDevice::AddFullBarrier(cmd);
		device.EndFrame();
		device.WaitIdle();

		vmaInvalidateAllocation(device.GetAllocator(), (VmaAllocation)pHitAlloc, 0, VK_WHOLE_SIZE);
		bool bHardwareOk = true;
		for(int i=0; i<lRayCount; ++i)
		{
			bool bExpHit = vExpectedT[i] >= 0.0f;
			bool bGotHit = pHits[i] >= 0.0f;
			if(bExpHit != bGotHit || (bExpHit && fabsf(vExpectedT[i] - pHits[i]) > 1e-3f))
			{
				printf("Hardware mismatch ray %d: expected %f got %f\n", i, vExpectedT[i], pHits[i]);
				bHardwareOk = false;
			}
		}
		Check(bHardwareOk, "hardware ray query matches CPU reference");

		hardwareCompute.Destroy();
		accel.Destroy();
	}
	else
	{
		printf("Ray query not supported, hardware path skipped\n");
	}

	softwareCompute.Destroy();
	device.DestroyBuffer(nodeBuffer, pNodeAlloc);
	device.DestroyBuffer(triBuffer, pTriAlloc);
	device.DestroyBuffer(rayBuffer, pRayAlloc);
	device.DestroyBuffer(hitBuffer, pHitAlloc);

	int lValidationErrors = device.GetValidationErrorCount();
	device.Destroy();

	printf("Validation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");

	printf(glFailures==0 ? "ALL PASSED\n" : "%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
