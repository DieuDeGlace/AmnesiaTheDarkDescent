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

//Ray test: traces random rays against static geometry and moved, scaled and mirrored objects with the same shader code
//as the lighting, and compares with a test of every triangle on the CPU. Hardware (if there is any) and software.
//Offscreen, no window. Run with no arguments. Exit code 0 = pass.

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanShaderCompiler.h"
#include "impl/vulkan/VulkanCompute.h"
#include "impl/vulkan/VulkanLightingScene.h"
#include "impl/vulkan/VulkanLightingShaders.h"

#include "math/Math.h"
#include "system/LowLevelSystem.h"

#include <cstdio>
#include <cstdlib>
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

//////////////////////////////////////////////////////////////////////////
// SCENE
//////////////////////////////////////////////////////////////////////////

struct cTestTriangle
{
	cVector3f mvP[3];
	cVector3f mvNormal;
	bool mbCastShadows;
};

struct cTestRay
{
	float mvOrigin[4];	//w max distance
	float mvDir[4];
};

struct cTestResult
{
	float mvNormal[3];
	float mfT;			//-1 if nothing was hit
	float mvAlbedo[3];
	float mfShadow;		//1 if something that casts shadows was hit
};

static float Rand(float afMin, float afMax){ return afMin + (afMax - afMin) * (float)rand() / (float)RAND_MAX;}
static cVector3f RandVec(float afMin, float afMax){ return cVector3f(Rand(afMin,afMax), Rand(afMin,afMax), Rand(afMin,afMax));}

static bool TraceTriangle(const cTestTriangle& aTri, const cVector3f& avOrigin, const cVector3f& avDir, float *apT)
{
	cVector3f vEdge1 = aTri.mvP[1] - aTri.mvP[0], vEdge2 = aTri.mvP[2] - aTri.mvP[0];
	cVector3f vP = cMath::Vector3Cross(avDir, vEdge2);
	float fDet = cMath::Vector3Dot(vEdge1, vP);
	if(fabsf(fDet) < 1e-10f) return false;
	cVector3f vT = avOrigin - aTri.mvP[0];
	float fU = cMath::Vector3Dot(vT, vP) / fDet;
	cVector3f vQ = cMath::Vector3Cross(vT, vEdge1);
	float fV = cMath::Vector3Dot(avDir, vQ) / fDet;
	if(fU < 0 || fV < 0 || fU + fV > 1) return false;
	*apT = cMath::Vector3Dot(vEdge2, vQ) / fDet;
	return *apT > 0.01f;
}

//////////////////////////////////////////////////////////////////////////
// SHADER
//////////////////////////////////////////////////////////////////////////

static const char *gpTracePass =
R"GLSL(
layout(local_size_x = 1) in;
struct cRay { vec4 vOrigin; vec4 vDir; };
struct cResult { vec3 vNormal; float fT; vec3 vAlbedo; float fShadow; };
layout(std430, binding = 4) readonly buffer cRays { cRay gvRays[]; };
layout(std430, binding = 5) writeonly buffer cResults { cResult gvResults[]; };
void main()
{
	cRay ray = gvRays[gl_GlobalInvocationID.x];
	cResult result = cResult(vec3(0.0), -1.0, vec3(0.0), 0.0);
	cHit hit;
	if(TraceClosest(ray.vOrigin.xyz, ray.vDir.xyz, ray.vOrigin.w, kRayMask_Light, hit))
	{
		GetSurface(hit, result.vNormal, result.vAlbedo);
		result.fT = hit.fT;
	}
	if(TraceAny(ray.vOrigin.xyz, ray.vDir.xyz, ray.vOrigin.w, kRayMask_Shadow)) result.fShadow = 1.0;
	gvResults[gl_GlobalInvocationID.x] = result;
}
)GLSL";

//////////////////////////////////////////////////////////////////////////
// TEST
//////////////////////////////////////////////////////////////////////////

static void TestScene(cVulkanDevice& aDevice, bool abSoftware)
{
	printf("\nRays in %s\n", abSoftware ? "software" : "hardware");
	srand(1234);

	cVulkanLightingScene scene;
	Check(scene.Init(&aDevice, abSoftware) && scene.IsSoftware()==abSoftware, "init scene");

	////////////////////////////
	// Static triangles, every third does not cast shadows
	std::vector<cLightingTriangle> vStatic;
	std::vector<cTestTriangle> vAll;
	for(int i=0; i<600; ++i)
	{
		cTestTriangle test;
		test.mvP[0] = RandVec(-8,8);
		test.mvP[1] = test.mvP[0] + RandVec(-1.5f,1.5f);
		test.mvP[2] = test.mvP[0] + RandVec(-1.5f,1.5f);
		test.mvNormal = cMath::Vector3Cross(test.mvP[1]-test.mvP[0], test.mvP[2]-test.mvP[0]);
		test.mvNormal.Normalize();
		test.mbCastShadows = i%3 != 0;
		vAll.push_back(test);

		cLightingTriangle tri;
		memcpy(tri.mvP0, test.mvP[0].v, 12); memcpy(tri.mvP1, test.mvP[1].v, 12); memcpy(tri.mvP2, test.mvP[2].v, 12);
		for(int j=0; j<3; ++j) tri.mvAlbedo[j] = 0.2f;
		tri.mbCastShadows = test.mbCastShadows;
		vStatic.push_back(tri);
	}

	VkCommandBuffer cmd = aDevice.BeginFrame();
	scene.SetStaticGeometry(&vStatic[0], (int)vStatic.size());
	scene.BeginFrame();

	////////////////////////////
	// Objects that share two meshes. The vertex normals are the opposite of what the order of the vertices says.
	std::vector<float> vPositions[2], vNormals[2];
	std::vector<unsigned int> vIndices;
	for(unsigned int i=0; i<30*3; ++i) vIndices.push_back(i);
	for(int m=0; m<2; ++m)
	for(int i=0; i<30; ++i)
	{
		cVector3f vP[3];
		vP[0] = RandVec(-1,1); vP[1] = RandVec(-1,1); vP[2] = RandVec(-1,1);
		cVector3f vNormal = cMath::Vector3Cross(vP[1]-vP[0], vP[2]-vP[0]) * -1.0f;
		vNormal.Normalize();
		for(int j=0; j<3; ++j)
		{
			vPositions[m].insert(vPositions[m].end(), vP[j].v, vP[j].v + 3);
			vPositions[m].push_back(1);
			vNormals[m].insert(vNormals[m].end(), vNormal.v, vNormal.v + 3);
		}
	}
	for(int i=0; i<40; ++i)
	{
		const int lMesh = i%2;
		cVector3f vScale = RandVec(0.5f,2.0f);
		if(i%5 == 0) vScale.x = -vScale.x;
		cMatrixf mtxWorld = cMath::MatrixMul(cMath::MatrixRotate(RandVec(0,6), eEulerRotationOrder_XYZ), cMath::MatrixScale(vScale));
		mtxWorld.SetTranslation(RandVec(-8,8));

		cLightingMesh mesh;
		memset(&mesh, 0, sizeof(mesh));
		mesh.mlId = 10 + lMesh;
		mesh.mpPositions = &vPositions[lMesh][0];
		mesh.mlPositionStride = 4;
		mesh.mpNormals = &vNormals[lMesh][0];
		mesh.mlVertexNum = 90;
		mesh.mpIndices = &vIndices[0];
		mesh.mlIndexNum = 90;
		mesh.mvAlbedo[0] = 1; mesh.mvAlbedo[1] = 0.6f;
		scene.AddObject(mesh, mtxWorld, i%4 != 0);

		cMatrixf mtxNormal = cMath::MatrixInverse(mtxWorld).GetTranspose();
		for(int t=0; t<30; ++t)
		{
			cTestTriangle test;
			for(int j=0; j<3; ++j)
			{
				const float *pPos = &vPositions[lMesh][(t*3 + j)*4];
				test.mvP[j] = cMath::MatrixMul(mtxWorld, cVector3f(pPos[0], pPos[1], pPos[2]));
			}
			const float *pNormal = &vNormals[lMesh][t*9];
			test.mvNormal = cMath::MatrixMul3x3(mtxNormal, cVector3f(pNormal[0], pNormal[1], pNormal[2]));
			test.mvNormal.Normalize();
			test.mbCastShadows = i%4 != 0;
			vAll.push_back(test);
		}
	}
	Check(scene.GetMeshNum() == 2 && scene.GetInstanceNum() == 42, "objects share their meshes");
	Check(scene.Build(cmd), "build scene");

	////////////////////////////
	// Trace
	const int lRayNum = 4096;
	cVulkanFrameAlloc frameData, rays;
	scene.AllocUpload(256, 256, &frameData);
	scene.AllocUpload(lRayNum * sizeof(cTestRay), 256, &rays);
	memset(frameData.mpData, 0, 256);
	((int*)frameData.mpData)[16 + 4*7 + 2] = scene.GetInstanceNum();	//vCounts.z
	cTestRay *pRays = (cTestRay*)rays.mpData;
	std::vector<cTestRay> vRays(lRayNum);
	for(int i=0; i<lRayNum; ++i)
	{
		cVector3f vOrigin = RandVec(-9,9), vDir = RandVec(-1,1);
		vDir.Normalize();
		if(i%50 == 0) vDir = cVector3f(0, i%100 == 0 ? 1.0f : -1.0f, 0);
		memcpy(vRays[i].mvOrigin, vOrigin.v, 12);
		memcpy(vRays[i].mvDir, vDir.v, 12);
		vRays[i].mvOrigin[3] = Rand(2,20);
		vRays[i].mvDir[3] = 0;
	}
	memcpy(pRays, &vRays[0], lRayNum * sizeof(cTestRay));

	VkBuffer resultBuffer;
	void *pResultAlloc, *pResultData;
	Check(aDevice.CreateMappedBuffer(lRayNum * sizeof(cTestResult), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, &resultBuffer, &pResultAlloc, &pResultData), "create result buffer");

	std::vector<cVulkanComputeBinding> vBindings;
	vBindings.push_back(cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER));
	vBindings.push_back(cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER));
	vBindings.push_back(cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER));
	vBindings.push_back(cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER));
	if(abSoftware==false) vBindings.push_back(cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR));

	cVulkanComputeResources resources;
	resources.SetBuffer(0, frameData.mBuffer, frameData.mlOffset, 256);
	resources.SetBuffer(2, scene.GetInstanceData().mBuffer, scene.GetInstanceData().mlOffset, scene.GetInstanceDataSize());
	resources.SetBuffer(4, rays.mBuffer, rays.mlOffset, lRayNum * sizeof(cTestRay));
	resources.SetBuffer(5, resultBuffer, 0, lRayNum * sizeof(cTestResult));
	if(abSoftware==false) resources.SetAccelerationStructure(3, scene.GetTopLevel());

	cVulkanShaderCompiler compiler;
	cVulkanCompute pass;
	tString sSource = tString(abSoftware ? gpLightingHeaderSoftware : gpLightingHeaderHardware) + gpLightingCommon + gpLightingTrace + gpTracePass;
	Check(pass.Create(&aDevice, &compiler, sSource, "RayTraceTest", &vBindings[0], (int)vBindings.size()), "create trace pass");
	Check(pass.Dispatch(cmd, resources, lRayNum), "trace");
	cVulkanDevice::AddFullBarrier(cmd);
	aDevice.EndFrame();
	aDevice.WaitIdle();

	////////////////////////////
	// Compare with all triangles. Rays that only just hit or miss an edge may differ.
	const cTestResult *pResults = (const cTestResult*)pResultData;
	int lHits=0, lWrongT=0, lWrongNormal=0, lWrongColor=0, lWrongShadow=0;
	for(int i=0; i<lRayNum; ++i)
	{
		cVector3f vOrigin(vRays[i].mvOrigin[0], vRays[i].mvOrigin[1], vRays[i].mvOrigin[2]);
		cVector3f vDir(vRays[i].mvDir[0], vRays[i].mvDir[1], vRays[i].mvDir[2]);
		float fBest = vRays[i].mvOrigin[3];
		int lBest = -1;
		bool bShadow = false;
		for(size_t t=0; t<vAll.size(); ++t)
		{
			float fT;
			if(TraceTriangle(vAll[t], vOrigin, vDir, &fT)==false || fT >= vRays[i].mvOrigin[3]) continue;
			if(vAll[t].mbCastShadows) bShadow = true;
			if(fT < fBest){ fBest = fT; lBest = (int)t;}
		}

		if(bShadow != (pResults[i].mfShadow > 0.5f)) ++lWrongShadow;
		if(fabsf((lBest >= 0 ? fBest : -1.0f) - pResults[i].mfT) > 0.002f){ ++lWrongT; continue;}
		if(lBest < 0) continue;

		++lHits;
		cVector3f vNormal(pResults[i].mvNormal[0], pResults[i].mvNormal[1], pResults[i].mvNormal[2]);
		if(cMath::Vector3Dot(vNormal, vAll[lBest].mvNormal) < 0.999f) ++lWrongNormal;
		float fRed = lBest < 600 ? 0.2f : 1.0f;
		if(fabsf(pResults[i].mvAlbedo[0] - fRed) > 0.01f) ++lWrongColor;
	}
	printf("     %d rays, %d hits. Wrong: %d distance, %d normal, %d color, %d shadow\n", lRayNum, lHits, lWrongT, lWrongNormal, lWrongColor, lWrongShadow);
	Check(lHits > lRayNum/4, "many rays hit something");
	Check(lWrongT <= 4, "distance");
	Check(lWrongNormal <= 4, "normal");
	Check(lWrongColor <= 4, "color");
	Check(lWrongShadow <= 4, "shadow rays only hit what casts shadows");

	pass.Destroy();
	aDevice.DestroyBuffer(resultBuffer, pResultAlloc);
	scene.Destroy();
}

//----------------------------------------------------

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

	if(device.GetRayQuerySupported())	TestScene(device, false);
	else								printf("No ray tracing hardware, skipped\n");
	TestScene(device, true);

	int lValidationErrors = device.GetValidationErrorCount();
	device.Destroy();
	printf("\nValidation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");

	if(glFailures==0)	printf("ALL PASSED\n");
	else				printf("%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}
