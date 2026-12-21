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

#ifndef HPL_VULKAN_LIGHTING_SHADERS_H
#define HPL_VULKAN_LIGHTING_SHADERS_H

namespace hpl {

	//-----------------------------------------

	//Compute shaders of cVulkanLighting. Each pass is put together from parts:
	//
	//	header (hardware or software) + common + [trace] + [G-buffer] + pass
	//
	//The bindings are the same in all passes, see eLightingBinding in VulkanLighting.cpp.

	//-----------------------------------------

	static const char *gpLightingHeaderHardware =
R"GLSL(#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_ray_query : require
#define HARDWARE_RAYS
)GLSL";

	static const char *gpLightingHeaderSoftware =
R"GLSL(#version 460
#extension GL_EXT_buffer_reference : require
)GLSL";

	//-----------------------------------------

	static const char *gpLightingCommon =
R"GLSL(
//Same as cLightingLight
struct cLight
{
	vec4 vPosRadius;
	vec4 vDirHalfAngle;
	vec4 vDiffuse;
	vec4 vParams;			//x source radius, y type, z shadow strength, w radius of the ring of flames
	vec4 vBoxExtents;
	vec4 vShadowSource;		//w distance where nothing casts shadows
};

//Same as cLightingGpuFrame
layout(std140, row_major, binding = 0) uniform cFrame
{
	mat4 mtxInvView;
	vec4 vCameraPos;
	vec4 vFarPlane;			//xy half size of the far plane, z distance to it, w strength of the haze around flames
	ivec4 vScreen;			//xy size, z shadow scale, w shadow rays for each light
	ivec4 vShadowSize;		//xy size, z if shadows are soft, w if there is a specular texture
	ivec4 vProbeBase;		//xyz cell of the first probe, w rays for each probe
	ivec4 vProbeDims;		//xyz number of probes, w lights that are drawn here
	vec4 vProbeParams;		//x distance between probes, y 1 if light is physical, z strength of the indirect light
	ivec4 vCounts;			//x shadow lights, y all lights, z instances, w frame
	ivec4 vGather;			//x if indirect light is gathered on the screen, y if there is a last frame of it, zw size
	mat4 mtxOldView;		//Camera of the last frame
	vec4 vOldFarPlane;
} gFrame;

//The lights with ray traced shadows are first, then the others that are drawn here
layout(std430, binding = 1) readonly buffer cLights { cLight gvLights[]; };

const int kLightType_Spot = 1;
const int kLightType_Box = 2;
const int kLightType_Directional = 3;
const int kLightType_Flame = 4;

const float kPi = 3.14159265;
const float kGoldenAngle = 2.39996323;
const float kBlockAngle = 1.66897;	//A fourth of a turn, and a fourth of the distance between 16 points on a ring

//////////////////////////////////////////////////
// Physical light. Colors are made for the screen, light can only be added up in linear space.

bool IsPhysical()
{
	return gFrame.vProbeParams.y > 0.5;
}

vec3 ToLinear(vec3 avColor)
{
	return pow(max(avColor, vec3(0.0)), vec3(2.2));
}

//Inverse square, reaches zero at the radius. A flame has some size, so it does not go to infinity.
float GetFlameFalloff(float afDistSqr, float afRadius)
{
	float fPart = afDistSqr / (afRadius * afRadius);
	float fEdge = max(1.0 - fPart * fPart, 0.0);
	return fEdge * fEdge / (afDistSqr + 0.01);
}

//Far from a flame there is too little light for anyone to see the shadow
float GetFlameShadowStrength(vec3 avLight)
{
	return smoothstep(0.0015, 0.004, max(avLight.r, max(avLight.g, avLight.b)));
}
)GLSL";

	//-----------------------------------------

	static const char *gpLightingTrace =
R"GLSL(
layout(buffer_reference, std430, buffer_reference_align = 8) readonly buffer cSurfaces { uvec2 v[]; };

struct cNode { float vMin[3]; int lLeft; float vMax[3]; int lRight; int lTriangleCount; int vPadding[3]; };
struct cTriangle { vec4 vP0; vec4 vP1; vec4 vP2; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer cNodes { cNode v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer cTriangles { cTriangle v[]; };

//Same as cVulkanSceneInstance
struct cInstance
{
	vec4 vWorldToObject[3];
	cSurfaces surfaces;
	cNodes nodes;
	cTriangles triangles;
	uint lRayMask;
	uint lPadding;
	vec4 vMin;
	vec4 vMax;
};
layout(std430, binding = 2) readonly buffer cInstances { cInstance gvInstances[]; };

const uint kRayMask_Shadow = 1;
const uint kRayMask_Light = 2;
const float kRayMinT = 0.01;

struct cHit
{
	float fT;
	int lInstance;
	int lTriangle;
};

#ifdef HARDWARE_RAYS
//////////////////////////////////////////////////
// Ray tracing hardware

layout(binding = 3) uniform accelerationStructureEXT gTopLevel;

bool TraceClosest(vec3 avOrigin, vec3 avDir, float afMaxT, uint alMask, out cHit aHit)
{
	rayQueryEXT query;
	rayQueryInitializeEXT(query, gTopLevel, gl_RayFlagsOpaqueEXT, alMask, avOrigin, kRayMinT, avDir, afMaxT);
	rayQueryProceedEXT(query);
	if(rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT) return false;

	aHit.fT = rayQueryGetIntersectionTEXT(query, true);
	aHit.lInstance = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
	aHit.lTriangle = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
	return true;
}

bool TraceAny(vec3 avOrigin, vec3 avDir, float afMaxT, uint alMask)
{
	rayQueryEXT query;
	rayQueryInitializeEXT(query, gTopLevel, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT, alMask, avOrigin, kRayMinT, avDir, afMaxT);
	rayQueryProceedEXT(query);
	return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

#else
//////////////////////////////////////////////////
// BVH traversal in the shader

bool IntersectBox(vec3 avMin, vec3 avMax, vec3 avOrigin, vec3 avInvDir, float afMaxT)
{
	vec3 vT0 = (avMin - avOrigin) * avInvDir;
	vec3 vT1 = (avMax - avOrigin) * avInvDir;
	vec3 vNear = min(vT0, vT1);
	vec3 vFar = max(vT0, vT1);
	return max(max(vNear.x, vNear.y), max(vNear.z, kRayMinT)) <= min(min(vFar.x, vFar.y), min(vFar.z, afMaxT));
}

//Moller-Trumbore, negative if there is no hit
float IntersectTriangle(cTriangle aTri, vec3 avOrigin, vec3 avDir)
{
	vec3 vEdge1 = aTri.vP1.xyz - aTri.vP0.xyz;
	vec3 vEdge2 = aTri.vP2.xyz - aTri.vP0.xyz;
	vec3 vP = cross(avDir, vEdge2);
	float fDet = dot(vEdge1, vP);
	if(abs(fDet) < 1e-10) return -1.0;

	vec3 vT = avOrigin - aTri.vP0.xyz;
	float fU = dot(vT, vP) / fDet;
	vec3 vQ = cross(vT, vEdge1);
	float fV = dot(avDir, vQ) / fDet;
	if(fU < 0.0 || fV < 0.0 || fU + fV > 1.0) return -1.0;
	return dot(vEdge2, vQ) / fDet;
}

vec3 GetInverseDir(vec3 avDir)
{
	return 1.0 / mix(avDir, vec3(1e-12), lessThan(abs(avDir), vec3(1e-12)));
}

bool Trace(vec3 avOrigin, vec3 avDir, float afMaxT, uint alMask, bool abAnyHit, out cHit aHit)
{
	aHit = cHit(afMaxT, -1, -1);
	vec3 vWorldInvDir = GetInverseDir(avDir);
	int vStack[48];

	for(int i = 0; i < gFrame.vCounts.z; ++i)
	{
		if((gvInstances[i].lRayMask & alMask) == 0) continue;
		if(IntersectBox(gvInstances[i].vMin.xyz, gvInstances[i].vMax.xyz, avOrigin, vWorldInvDir, aHit.fT) == false) continue;

		//In object space. The direction keeps its scale, so the distances are still the same.
		vec4 vRow0 = gvInstances[i].vWorldToObject[0];
		vec4 vRow1 = gvInstances[i].vWorldToObject[1];
		vec4 vRow2 = gvInstances[i].vWorldToObject[2];
		vec3 vOrigin = vec3(dot(vRow0, vec4(avOrigin, 1.0)), dot(vRow1, vec4(avOrigin, 1.0)), dot(vRow2, vec4(avOrigin, 1.0)));
		vec3 vDir = vec3(dot(vRow0.xyz, avDir), dot(vRow1.xyz, avDir), dot(vRow2.xyz, avDir));
		vec3 vInvDir = GetInverseDir(vDir);
		cNodes nodes = gvInstances[i].nodes;
		cTriangles triangles = gvInstances[i].triangles;

		int lStackSize = 1;
		vStack[0] = 0;
		while(lStackSize > 0)
		{
			cNode node = nodes.v[vStack[--lStackSize]];
			if(IntersectBox(vec3(node.vMin[0], node.vMin[1], node.vMin[2]), vec3(node.vMax[0], node.vMax[1], node.vMax[2]), vOrigin, vInvDir, aHit.fT) == false) continue;

			if(node.lTriangleCount == 0)
			{
				if(lStackSize + 2 > 48) continue;
				vStack[lStackSize++] = node.lRight;
				vStack[lStackSize++] = node.lLeft;
				continue;
			}
			for(int j = node.lLeft; j < node.lLeft + node.lTriangleCount; ++j)
			{
				cTriangle tri = triangles.v[j];
				float fT = IntersectTriangle(tri, vOrigin, vDir);
				if(fT < kRayMinT || fT >= aHit.fT) continue;

				aHit = cHit(fT, i, floatBitsToInt(tri.vP0.w));
				if(abAnyHit) return true;
			}
		}
	}
	return aHit.lInstance >= 0;
}

bool TraceClosest(vec3 avOrigin, vec3 avDir, float afMaxT, uint alMask, out cHit aHit)
{
	return Trace(avOrigin, avDir, afMaxT, alMask, false, aHit);
}

bool TraceAny(vec3 avOrigin, vec3 avDir, float afMaxT, uint alMask)
{
	cHit hit;
	return Trace(avOrigin, avDir, afMaxT, alMask, true, hit);
}
#endif

//////////////////////////////////////////////////
// Surfaces

//Opposite of PackNormal in VulkanLightingScene.cpp
vec3 UnpackNormal(uint alNormal)
{
	vec2 vOct = unpackSnorm2x16(alNormal);
	vec3 vNormal = vec3(vOct, 1.0 - abs(vOct.x) - abs(vOct.y));
	if(vNormal.z < 0.0) vNormal.xy = (1.0 - abs(vNormal.yx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(vNormal.xy, vec2(0.0)));
	return vNormal;
}

void GetSurface(cHit aHit, out vec3 avNormal, out vec3 avAlbedo)
{
	uvec2 vSurface = gvInstances[aHit.lInstance].surfaces.v[aHit.lTriangle];
	vec3 vNormal = UnpackNormal(vSurface.x);
	avNormal = normalize(	gvInstances[aHit.lInstance].vWorldToObject[0].xyz * vNormal.x +
							gvInstances[aHit.lInstance].vWorldToObject[1].xyz * vNormal.y +
							gvInstances[aHit.lInstance].vWorldToObject[2].xyz * vNormal.z);
	avAlbedo = unpackUnorm4x8(vSurface.y).rgb;
}

//Lamps are modelled around the light, so nothing within the clearance casts a shadow
bool IsLightVisible(vec3 avPos, vec3 avLightPos, float afClearance)
{
	vec3 vToLight = avLightPos - avPos;
	float fDistance = length(vToLight);
	if(fDistance <= afClearance + kRayMinT) return true;
	return TraceAny(avPos, vToLight / fDistance, fDistance - afClearance, kRayMask_Shadow) == false;
}
)GLSL";

	//-----------------------------------------

	static const char *gpLightingGBuffer =
R"GLSL(
layout(binding = 14, rgba8) readonly uniform image2D gNormalMap;
layout(binding = 15, rgba8) readonly uniform image2D gDepthMap;

//0-1 where 1 is the far plane. 0 where nothing has been drawn.
float GetDepth(ivec2 avPixel)
{
	return dot(imageLoad(gDepthMap, avPixel).rgb, vec3(1.0, 1.0 / 255.0, 1.0 / 65025.0));
}

vec3 GetViewPos(ivec2 avPixel, float afDepth)
{
	vec2 vScreenPos = (vec2(avPixel) + 0.5) / vec2(gFrame.vScreen.xy) * 2.0 - 1.0;
	return vec3(vScreenPos * gFrame.vFarPlane.xy, -gFrame.vFarPlane.z) * afDepth;
}

vec3 GetViewNormal(ivec2 avPixel)
{
	return normalize(imageLoad(gNormalMap, avPixel).rgb * 2.0 - 1.0);
}

//The pixel that a pixel in the shadow map is traced for
ivec2 ShadowToScreen(ivec2 avPixel)
{
	return min(avPixel * gFrame.vScreen.z + gFrame.vScreen.z / 2, gFrame.vScreen.xy - 1);
}

//The same for the gathered indirect light, that always has a fourth of the resolution
ivec2 GatherToScreen(ivec2 avPixel)
{
	return min(avPixel * 4 + 2, gFrame.vScreen.xy - 1);
}

//If a position is on the same flat surface. Keeps shadows from leaking over edges when filtering.
bool IsSameSurface(vec3 avPos, vec3 avNormal, vec3 avOtherPos)
{
	return abs(dot(avOtherPos - avPos, avNormal)) < 0.02 - avPos.z * 0.01;
}
)GLSL";

	//-----------------------------------------

	//Direct light where a ray has hit something
	static const char *gpLightingDirectLight =
R"GLSL(
uint glSeed;

float GetRandom()
{
	glSeed = glSeed * 747796405u + 2891336453u;
	uint lX = ((glSeed >> ((glSeed >> 28) + 4u)) ^ glSeed) * 277803737u;
	return float((lX >> 22) ^ lX) * (1.0 / 4294967296.0);
}

float GetLuminance(vec3 avColor)
{
	return dot(avColor, vec3(0.299, 0.587, 0.114));
}

vec3 GetUnshadowedLight(cLight aLight, vec3 avPos, vec3 avNormal)
{
	vec3 vToLight = aLight.vPosRadius.xyz - avPos;
	float fDistSqr = dot(vToLight, vToLight);
	float fRadiusSqr = aLight.vPosRadius.w * aLight.vPosRadius.w;
	if(fDistSqr >= fRadiusSqr) return vec3(0.0);

	vToLight *= inversesqrt(max(fDistSqr, 1e-8));
	if(int(aLight.vParams.y) == kLightType_Flame)
	{
		//Very bright spots next to the flame are noise to the probes
		return min(aLight.vDiffuse.rgb * GetFlameFalloff(fDistSqr, aLight.vPosRadius.w), vec3(2.0)) * max(dot(avNormal, vToLight), 0.0);
	}

	float fFalloff = 1.0 - fDistSqr / fRadiusSqr;
	float fLight = max(dot(avNormal, vToLight), 0.0) * fFalloff * fFalloff;
	if(int(aLight.vParams.y) == kLightType_Spot)
	{
		float fCosHalf = aLight.vDirHalfAngle.w;
		float fEdge = clamp((dot(-vToLight, aLight.vDirHalfAngle.xyz) - fCosHalf) / max(1.0 - fCosHalf, 0.0001), 0.0, 1.0);
		fLight *= fEdge * fEdge;
	}
	return IsPhysical() ? ToLinear(aLight.vDiffuse.rgb * fLight) : aLight.vDiffuse.rgb * fLight;
}

//All lights are added up, but only one shadow ray is traced. A light is picked as often as its share of the total,
//and then stands in for all of them. The average over many rays is the same as with shadows for each light.
vec3 GetDirectLight(vec3 avPos, vec3 avNormal)
{
	vec3 vAmbient = vec3(0.0);
	vec3 vPicked = vec3(0.0);
	float fPickedWeight = 0.0;
	float fTotalWeight = 0.0;
	int lPicked = -1;
	for(int i = 0; i < gFrame.vCounts.y; ++i)
	{
		int lType = int(gvLights[i].vParams.y);
		if(lType == kLightType_Directional) continue;
		if(lType == kLightType_Box)
		{
			if(all(lessThan(abs(avPos - gvLights[i].vPosRadius.xyz), gvLights[i].vBoxExtents.xyz * 0.5)))
				vAmbient += IsPhysical() ? ToLinear(gvLights[i].vDiffuse.rgb) : gvLights[i].vDiffuse.rgb;
			continue;
		}

		vec3 vLight = GetUnshadowedLight(gvLights[i], avPos, avNormal);
		float fWeight = GetLuminance(vLight);
		if(fWeight <= 0.00001) continue;

		fTotalWeight += fWeight;
		if(GetRandom() * fTotalWeight <= fWeight)
		{
			lPicked = i;
			vPicked = vLight;
			fPickedWeight = fWeight;
		}
	}

	if(lPicked < 0) return vAmbient;
	vec4 vSource = gvLights[lPicked].vShadowSource;
	float fRingAngle = GetRandom() * 6.2831853;
	vSource.xz += vec2(cos(fRingAngle), sin(fRingAngle)) * gvLights[lPicked].vParams.w;
	if(IsLightVisible(avPos + avNormal * 0.03, vSource.xyz, vSource.w) == false) return vAmbient;
	return vAmbient + vPicked * (fTotalWeight / fPickedWeight);
}
)GLSL";

	//-----------------------------------------

	//Reads the light in the probe grid
	static const char *gpLightingProbeLight =
R"GLSL(
//Same textures as in the probe pass
layout(binding = 9) uniform sampler3D gProbe0;
layout(binding = 10) uniform sampler3D gProbeX;
layout(binding = 11) uniform sampler3D gProbeY;
layout(binding = 12) uniform sampler3D gProbeZ;

//Fades out before the edge of the grid is reached
float GetGridFade(vec3 avPos)
{
	vec3 vEdge = vec3(gFrame.vProbeDims.xyz / 2 - 1) - abs(avPos - gFrame.vCameraPos.xyz) / gFrame.vProbeParams.x;
	return clamp(min(vEdge.x, min(vEdge.y, vEdge.z)) / 1.5, 0.0, 1.0);
}

vec3 GetIndirectLight(vec3 avPos, vec3 avNormal, vec3 avToCamera)
{
	float fSpacing = gFrame.vProbeParams.x;
	float fFade = GetGridFade(avPos);
	if(fFade <= 0.0) return vec3(0.0);

	//Away from the surface, so that probes on the other side of a wall count less
	vec3 vSamplePos = avPos + (avNormal * 0.3 + avToCamera * 0.1) * fSpacing;
	vec3 vCoord = vSamplePos / (fSpacing * vec3(gFrame.vProbeDims.xyz));

	vec4 vLight0 = textureLod(gProbe0, vCoord, 0.0);
	if(vLight0.w < 0.01) return vec3(0.0);
	vec3 vLight = vLight0.rgb;
	vLight += textureLod(gProbeX, vCoord, 0.0).rgb * avNormal.x;
	vLight += textureLod(gProbeY, vCoord, 0.0).rgb * avNormal.y;
	vLight += textureLod(gProbeZ, vCoord, 0.0).rgb * avNormal.z;

	//Probes that can not be used are 0 in all textures, so this takes them out of the average
	return max(vLight / vLight0.w, vec3(0.0)) * fFade;
}
)GLSL";

	//-----------------------------------------

	//Gathers the light that reaches each probe. A workgroup is one probe and the invocations share its rays.
	//The light is stored as spherical harmonics with two bands.
	static const char *gpLightingProbePass =
R"GLSL(
layout(local_size_x = 32) in;

layout(std430, binding = 4) readonly buffer cProbeUpdates { ivec4 gvProbeUpdates[]; };	//xyz cell, w if it is a new probe

layout(binding = 5, rgba16f) uniform image3D gProbe0;		//w is 1 if the probe can be used
layout(binding = 6, rgba16f) uniform image3D gProbeX;
layout(binding = 7, rgba16f) uniform image3D gProbeY;
layout(binding = 8, rgba16f) uniform image3D gProbeZ;

const float kRayMaxT = 20.0;
const float kMaxBackFaces = 0.25;	//A probe that sees more back faces than this is inside of something

shared vec4 gvSum0[32];				//w is number of back faces
shared vec4 gvSumX[32];
shared vec4 gvSumY[32];
shared vec4 gvSumZ[32];

void main()
{
	ivec4 vProbe = gvProbeUpdates[gl_WorkGroupID.x];
	vec3 vPos = (vec3(vProbe.xyz) + 0.5) * gFrame.vProbeParams.x;
	uint lIdx = gl_LocalInvocationIndex;

	////////////////////////////
	// New directions each time, the same turn for all rays of the probe
	uint lProbeSeed = (uint(vProbe.x) * 73856093u) ^ (uint(vProbe.y) * 19349663u) ^ (uint(vProbe.z) * 83492791u) ^ (uint(gFrame.vCounts.w) * 2654435761u);
	glSeed = lProbeSeed;
	GetRandom();
	float fTurn = GetRandom() * 2.0 * kPi;
	float fOffset = GetRandom();
	glSeed = lProbeSeed + lIdx * 7919u;
	GetRandom();

	vec4 vSum0 = vec4(0.0);
	vec4 vSumX = vec4(0.0);
	vec4 vSumY = vec4(0.0);
	vec4 vSumZ = vec4(0.0);
	for(int i = int(lIdx); i < gFrame.vProbeBase.w; i += 32)
	{
		//Evenly spread over the sphere in a spiral
		float fY = 1.0 - 2.0 * (float(i) + fOffset) / float(gFrame.vProbeBase.w);
		float fAngle = float(i) * kGoldenAngle + fTurn;
		float fWidth = sqrt(max(1.0 - fY * fY, 0.0));
		vec3 vDir = vec3(cos(fAngle) * fWidth, fY, sin(fAngle) * fWidth);

		cHit hit;
		if(TraceClosest(vPos, vDir, kRayMaxT, kRayMask_Light, hit) == false) continue;

		vec3 vNormal, vAlbedo;
		GetSurface(hit, vNormal, vAlbedo);
		if(dot(vNormal, vDir) > 0.0)
		{
			vSum0.w += 1.0;
			continue;
		}

		if(IsPhysical()) vAlbedo = ToLinear(vAlbedo);
		vec3 vLight = GetDirectLight(vPos + vDir * hit.fT, vNormal) * vAlbedo;
		vSum0.rgb += vLight;
		vSumX.rgb += vLight * vDir.x;
		vSumY.rgb += vLight * vDir.y;
		vSumZ.rgb += vLight * vDir.z;
	}
	gvSum0[lIdx] = vSum0;
	gvSumX[lIdx] = vSumX;
	gvSumY[lIdx] = vSumY;
	gvSumZ[lIdx] = vSumZ;
	barrier();
	if(lIdx != 0) return;

	for(int i = 1; i < 32; ++i)
	{
		vSum0 += gvSum0[i];
		vSumX += gvSumX[i];
		vSumY += gvSumY[i];
		vSumZ += gvSumZ[i];
	}

	////////////////////////////
	// The textures wrap, so a probe stays at the same place in them when the grid moves with the camera
	ivec3 vDims = gFrame.vProbeDims.xyz;
	ivec3 vTexel = ((vProbe.xyz % vDims) + vDims) % vDims;
	float fRays = float(gFrame.vProbeBase.w);
	if(vSum0.w > fRays * kMaxBackFaces)
	{
		imageStore(gProbe0, vTexel, vec4(0.0));
		imageStore(gProbeX, vTexel, vec4(0.0));
		imageStore(gProbeY, vTexel, vec4(0.0));
		imageStore(gProbeZ, vTexel, vec4(0.0));
		return;
	}

	//Constants of the spherical harmonics and the cosine lobe, so that the result is light / pi on a surface
	vec4 vNew0 = vec4(vSum0.rgb / fRays, 1.0);
	vec4 vNewX = vec4(vSumX.rgb * (2.0 / fRays), 0.0);
	vec4 vNewY = vec4(vSumY.rgb * (2.0 / fRays), 0.0);
	vec4 vNewZ = vec4(vSumZ.rgb * (2.0 / fRays), 0.0);

	////////////////////////////
	// Blend with the old value to get rid of noise, faster when the light has changed a lot
	vec4 vOld0 = imageLoad(gProbe0, vTexel);
	if(vProbe.w == 0 && vOld0.w > 0.5)
	{
		float fNew = GetLuminance(vNew0.rgb);
		float fOld = GetLuminance(vOld0.rgb);
		float fChange = abs(fNew - fOld) / max(max(fNew, fOld), 0.001);
		float fBlend = mix(0.12, 0.6, smoothstep(0.3, 0.8, fChange));
		vNew0 = mix(vOld0, vNew0, fBlend);
		vNewX = mix(imageLoad(gProbeX, vTexel), vNewX, fBlend);
		vNewY = mix(imageLoad(gProbeY, vTexel), vNewY, fBlend);
		vNewZ = mix(imageLoad(gProbeZ, vTexel), vNewZ, fBlend);
	}
	imageStore(gProbe0, vTexel, vNew0);
	imageStore(gProbeX, vTexel, vNewX);
	imageStore(gProbeY, vTexel, vNewY);
	imageStore(gProbeZ, vTexel, vNewZ);
}
)GLSL";

	//-----------------------------------------

	//Traces shadow rays to each shadow light. 4 bits for each light with how much of it is seen, 8 lights in each channel.
	//
	//Most of the screen is either fully lit or fully in shadow. So a fourth of the pixels in a workgroup trace one ray to each light
	//first, and when all of them agree the other pixels get the same result. Only the edges of shadows need all rays.
	//
	//The rays are put in a list that the entire workgroup shares. If each pixel traced its own, most of the GPU would wait for a few.
	static const char *gpLightingShadowPass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 18, rg32ui) writeonly uniform uimage2D gShadowMap;

const int kMaxLights = 16;
const uint kMinTests = 4u;		//Fewer pixels than this say too little about the others
const uint kGroupSize = 64u;
const uint kFewTests = 1u << 16;
const int kManyLights = 4;		//Pixels with more lights than this only test half of them
const uint kMaxRays = 64u;		//With more than this in the workgroup the pixels get one ray for each light

shared uint glLit;				//One bit for each light that at least one test ray has reached
shared uint glBlocked;			//The same for rays that were blocked
shared uint gvTests[kMaxLights];

shared vec3 gvPos[kGroupSize];
shared vec3 gvRayPos[kGroupSize];
shared uint gvVisible0[kGroupSize];
shared uint gvVisible1[kGroupSize];
shared uint gvItems[kGroupSize * kMaxLights];	//Pixel * 16 + light, and kFewTests
shared uint glTestNum;
shared uint glItemNum;

//Spreads the 16 patterns so that any 4x4 pixels have one of each
int GetPattern(ivec2 avPixel)
{
	const int vPattern[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
	return vPattern[(avPixel.y & 3) * 4 + (avPixel.x & 3)];
}

//One pixel in each 2x2, placed so that all rows and columns have some. A thin shadow can not hide between them.
bool IsTestPixel(ivec2 avPixel)
{
	return (avPixel.x & 1) == ((avPixel.y >> 1) & 1) && (avPixel.y & 1) == ((avPixel.x >> 1) & 1);
}

//Number 0-3 of the block of 4x4 pixels. Each has its own points on the light, so that 8x8 pixels have 4 times as many.
int GetBlock(ivec2 avPixel)
{
	return ((avPixel.y >> 2) & 1) * 2 + ((avPixel.x >> 2) & 1);
}

//If the light reaches a position, and is strong enough for anyone to see the shadow
bool IsLightUsed(int alLight, vec3 avPos, vec3 avNormal)
{
	vec4 vPosRadius = gvLights[alLight].vPosRadius;
	vec3 vToLight = vPosRadius.xyz - avPos;
	float fDistSqr = dot(vToLight, vToLight);
	if(fDistSqr >= vPosRadius.w * vPosRadius.w || dot(vToLight, avNormal) <= 0.0) return false;

	vec4 vDiffuse = gvLights[alLight].vDiffuse;
	vec4 vParams = gvLights[alLight].vParams;
	if(int(vParams.y) == kLightType_Flame) return vParams.z * GetFlameShadowStrength(vDiffuse.rgb * GetFlameFalloff(fDistSqr, vPosRadius.w)) > 0.0;

	float fStrongest = max(max(vDiffuse.r, vDiffuse.g), max(vDiffuse.b, vDiffuse.a));
	return fStrongest * vParams.z * (1.0 - fDistSqr / (vPosRadius.w * vPosRadius.w)) >= 0.002;
}

//Traces a ray to a point on a disk that faces the surface, as large as the light source.
//The disk also moves around the ring if the lamp has many flames.
bool TraceLight(int alLight, vec3 avPos, vec3 avRayPos, int alSample, int alSampleNum, int alBlock)
{
	vec4 vParams = gvLights[alLight].vParams;
	vec4 vSource = gvLights[alLight].vShadowSource;
	vec3 vDir = normalize(vSource.xyz - avPos);
	vec3 vSide = normalize(abs(vDir.y) < 0.9 ? cross(vDir, vec3(0.0, 1.0, 0.0)) : cross(vDir, vec3(1.0, 0.0, 0.0)));
	vec3 vUp = cross(vSide, vDir);
	float fSize = gFrame.vShadowSize.z != 0 ? vParams.x : 0.0;
	float fRing = gFrame.vShadowSize.z != 0 ? vParams.w : 0.0;
	//Without the ring all rays go to the middle, where there often is a part of the lamp
	float fClearance = fRing < vParams.w ? max(vSource.w, 0.5) : vSource.w;

	float fRadius = fSize * sqrt((float(alSample) + (float(alBlock) + 0.5) * 0.25) / float(alSampleNum));
	float fAngle = float(alSample) * kGoldenAngle + float(alBlock) * kBlockAngle;
	vec2 vCircle = vec2(cos(fAngle), sin(fAngle));
	vec3 vLightPos = vSource.xyz + (vSide * vCircle.x + vUp * vCircle.y) * fRadius + vec3(vCircle.x, 0.0, vCircle.y) * fRing;
	return IsLightVisible(avRayPos, vLightPos, fClearance);
}

void main()
{
	if(gl_LocalInvocationIndex == 0u)
	{
		glTestNum = 0u;
		glItemNum = 0u;
		glLit = 0u;
		glBlocked = 0u;
		for(int i = 0; i < kMaxLights; ++i) gvTests[i] = 0u;
	}
	barrier();

	////////////////////////////
	// What the pixel shows
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	const bool bInside = all(lessThan(vPixel, gFrame.vShadowSize.xy));
	ivec2 vScreenPixel = ShadowToScreen(vPixel);
	float fDepth = bInside ? GetDepth(vScreenPixel) : 0.0;

	const uint lIndex = gl_LocalInvocationIndex;
	uint lUsed = 0u;
	if(fDepth > 0.0001)
	{
		vec3 vViewPos = GetViewPos(vScreenPixel, fDepth);
		vec3 vNormal = mat3(gFrame.mtxInvView) * GetViewNormal(vScreenPixel);
		vec3 vPos = (gFrame.mtxInvView * vec4(vViewPos, 1.0)).xyz;
		gvPos[lIndex] = vPos;
		gvRayPos[lIndex] = vPos + vNormal * (0.03 - vViewPos.z * 0.001);	//Depth is less exact far away

		for(int i = 0; i < gFrame.vCounts.x; ++i)
		{
			if(IsLightUsed(i, vPos, vNormal)) lUsed |= 1u << i;
		}
	}
	gvVisible0[lIndex] = 0xFFFFFFFFu;
	gvVisible1[lIndex] = 0xFFFFFFFFu;

	////////////////////////////
	// Test rays. The 16 pixels use points all over the light. In low resolution they are too far apart.
	if(gFrame.vScreen.z <= 2 && IsTestPixel(vPixel))
	{
		const bool bMany = bitCount(lUsed) > kManyLights;
		for(uint lLeft = lUsed; lLeft != 0u; lLeft &= lLeft - 1u)
		{
			int lLight = findLSB(lLeft);
			if(bMany && (((vPixel.x >> 1) + (vPixel.y >> 1) + lLight) & 1) != 0) continue;
			gvItems[atomicAdd(glTestNum, 1u)] = lIndex * 16u + uint(lLight) + (bMany ? kFewTests : 0u);
		}
	}
	barrier();

	for(uint i = lIndex; i < glTestNum; i += kGroupSize)
	{
		uint lPixel = (gvItems[i] >> 4) & 63u;
		int lLight = int(gvItems[i] & 15u);
		int lSample = GetPattern(ivec2(lPixel & 7u, lPixel >> 3) >> 1);
		int lSampleNum = 16;
		if((gvItems[i] & kFewTests) != 0u)
		{
			//Either the first 8 or the last 8 are left. These are spread over the entire light.
			lSample &= 7;
			lSampleNum = 8;
		}
		if(TraceLight(lLight, gvPos[lPixel], gvRayPos[lPixel], lSample, lSampleNum, int(lPixel & 3u)))	atomicOr(glLit, 1u << lLight);
		else																			atomicOr(glBlocked, 1u << lLight);
		atomicAdd(gvTests[lLight], 1u);
	}
	barrier();

	////////////////////////////
	// All rays, for the lights where the test rays do not agree.
	for(uint lLeft = lUsed; lLeft != 0u; lLeft &= lLeft - 1u)
	{
		int lLight = findLSB(lLeft);
		const bool bLit = (glLit & (1u << lLight)) != 0u;
		const bool bBlocked = (glBlocked & (1u << lLight)) != 0u;
		if(bLit == bBlocked || gvTests[lLight] < kMinTests)
		{
			gvItems[atomicAdd(glItemNum, 1u)] = lIndex * 16u + uint(lLight);
		}
		else if(bBlocked)
		{
			uint lMask = ~(15u << ((lLight & 7) * 4));
			if(lLight < 8)	atomicAnd(gvVisible0[lIndex], lMask);
			else			atomicAnd(gvVisible1[lIndex], lMask);
		}
	}
	barrier();

	const int lRays = glItemNum * uint(gFrame.vScreen.w) > kMaxRays ? 1 : gFrame.vScreen.w;
	for(uint i = lIndex; i < glItemNum; i += kGroupSize)
	{
		uint lPixel = gvItems[i] >> 4;
		int lLight = int(gvItems[i] & 15u);
		ivec2 vLocal = ivec2(lPixel & 7u, lPixel >> 3);
		int lPattern = GetPattern(vLocal);
		int lBlock = GetBlock(vLocal);

		//The filter averages 16 pixels that all use different points, so there is no need for many rays here
		int lSeen = 0;
		for(int j = 0; j < lRays; ++j)
		{
			if(TraceLight(lLight, gvPos[lPixel], gvRayPos[lPixel], lPattern * lRays + j, 16 * lRays, lBlock)) ++lSeen;
		}
		//Half of the pixels round up, so that the average is right
		uint lVisible = uint((lSeen * 15 + (lPattern & (lRays - 1))) / lRays);
		uint lMask = ~((15u - lVisible) << ((lLight & 7) * 4));
		if(lLight < 8)	atomicAnd(gvVisible0[lPixel], lMask);
		else			atomicAnd(gvVisible1[lPixel], lMask);
	}
	barrier();

	if(bInside) imageStore(gShadowMap, vPixel, uvec4(gvVisible0[lIndex], gvVisible1[lIndex], 0u, 0u));
}
)GLSL";

	//-----------------------------------------

	//Averages 4x4 pixels, that is 16 points on the light. The result has 8 bits for each light, 4 lights in each channel.
	static const char *gpLightingShadowFilterPass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 18, rg32ui) readonly uniform uimage2D gShadowMap;
layout(binding = 19, rgba32ui) writeonly uniform uimage2D gFilteredShadowMap;
layout(binding = 22, r32ui) writeonly uniform uimage2D gShadowEdgeMap;		//One pixel for each workgroup, 1 if it has an edge

shared uint glEdge;

//From 4 to 8 bits
uvec4 ExpandShadows(uvec2 avValue)
{
	uvec4 vBits = uvec4(avValue.x & 0xFFFFu, avValue.x >> 16, avValue.y & 0xFFFFu, avValue.y >> 16);
	return ((vBits & 0xFu) | ((vBits & 0xF0u) << 4) | ((vBits & 0xF00u) << 8) | ((vBits & 0xF000u) << 12)) * 17u;
}

void Filter(ivec2 avPixel)
{
	ivec2 vScreenPixel = ShadowToScreen(avPixel);
	float fDepth = GetDepth(vScreenPixel);
	uvec2 vCenter = imageLoad(gShadowMap, avPixel).rg;
	if(fDepth <= 0.0001 || gFrame.vShadowSize.z == 0)
	{
		imageStore(gFilteredShadowMap, avPixel, ExpandShadows(vCenter));
		return;
	}

	//Nothing to do in places that are the same all around, and that is most of them
	uvec2 vValues[16];
	uvec2 vDifferent = uvec2(0u);
	for(int i = 0; i < 16; ++i)
	{
		vValues[i] = imageLoad(gShadowMap, clamp(avPixel + ivec2((i & 3) - 2, (i >> 2) - 2), ivec2(0), gFrame.vShadowSize.xy - 1)).rg;
		vDifferent |= vValues[i] ^ vCenter;
	}
	if(vDifferent == uvec2(0u))
	{
		imageStore(gFilteredShadowMap, avPixel, ExpandShadows(vCenter));
		return;
	}
	atomicOr(glEdge, 1u);
	vec3 vPos = GetViewPos(vScreenPixel, fDepth);
	vec3 vNormal = GetViewNormal(vScreenPixel);

	//Two lights are added up in each value, 16 bits is more than enough
	const uvec4 vShift = uvec4(0u, 4u, 8u, 12u);
	uvec4 vSum0 = uvec4(0u);
	uvec4 vSum1 = uvec4(0u);
	uint lCount = 0u;
	for(int i = 0; i < 16; ++i)
	{
		ivec2 vSample = clamp(avPixel + ivec2((i & 3) - 2, (i >> 2) - 2), ivec2(0), gFrame.vShadowSize.xy - 1);
		ivec2 vSampleScreen = ShadowToScreen(vSample);
		if(IsSameSurface(vPos, vNormal, GetViewPos(vSampleScreen, GetDepth(vSampleScreen))) == false) continue;

		vSum0 += (uvec4(vValues[i].x) >> vShift) & 0x000F000Fu;
		vSum1 += (uvec4(vValues[i].y) >> vShift) & 0x000F000Fu;
		++lCount;
	}
	if(lCount == 0u)
	{
		imageStore(gFilteredShadowMap, avPixel, ExpandShadows(vCenter));
		return;
	}

	const uvec4 vByte = uvec4(1u, 1u << 8, 1u << 16, 1u << 24);
	uvec4 vLow0 = ((vSum0 & 0xFFFFu) * 17u + lCount / 2u) / lCount * vByte;
	uvec4 vHigh0 = ((vSum0 >> 16) * 17u + lCount / 2u) / lCount * vByte;
	uvec4 vLow1 = ((vSum1 & 0xFFFFu) * 17u + lCount / 2u) / lCount * vByte;
	uvec4 vHigh1 = ((vSum1 >> 16) * 17u + lCount / 2u) / lCount * vByte;
	imageStore(gFilteredShadowMap, avPixel, uvec4(	vLow0.x | vLow0.y | vLow0.z | vLow0.w, vHigh0.x | vHigh0.y | vHigh0.z | vHigh0.w,
													vLow1.x | vLow1.y | vLow1.z | vLow1.w, vHigh1.x | vHigh1.y | vHigh1.z | vHigh1.w));
}

void main()
{
	if(gl_LocalInvocationIndex == 0u) glEdge = 0u;
	barrier();

	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(all(lessThan(vPixel, gFrame.vShadowSize.xy))) Filter(vPixel);
	barrier();

	if(gl_LocalInvocationIndex == 0u) imageStore(gShadowEdgeMap, ivec2(gl_WorkGroupID.xy), uvec4(glEdge, 0u, 0u, 0u));
}
)GLSL";

	//-----------------------------------------

	//The blocks of 4x4 pixels use different points on the light. This averages 3x3 filtered pixels with one block
	//between them, the middle counts the most. All points count the same then, so soft edges get 4 times as many steps and no pattern
	//from the blocks. The same size is used everywhere. With a size that depends on the edge, there is an outline where it changes.
	static const char *gpLightingShadowSmoothPass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 19, rgba32ui) readonly uniform uimage2D gFilteredShadowMap;
layout(binding = 21, rgba32ui) writeonly uniform uimage2D gSmoothShadowMap;
layout(binding = 22, r32ui) readonly uniform uimage2D gShadowEdgeMap;

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vShadowSize.xy))) return;

	//Most of the screen has no shadow edges
	uvec4 vCenter = imageLoad(gFilteredShadowMap, vPixel);
	ivec2 vMinTile = max(vPixel - 4, ivec2(0)) / 8;
	ivec2 vMaxTile = min(vPixel + 4, gFrame.vShadowSize.xy - 1) / 8;
	ivec2 vScreenPixel = ShadowToScreen(vPixel);
	float fDepth = GetDepth(vScreenPixel);
	if(fDepth <= 0.0001 ||
		(imageLoad(gShadowEdgeMap, vMinTile).r | imageLoad(gShadowEdgeMap, vMaxTile).r |
		imageLoad(gShadowEdgeMap, ivec2(vMinTile.x, vMaxTile.y)).r | imageLoad(gShadowEdgeMap, ivec2(vMaxTile.x, vMinTile.y)).r) == 0u)
	{
		imageStore(gSmoothShadowMap, vPixel, vCenter);
		return;
	}
	vec3 vPos = GetViewPos(vScreenPixel, fDepth);
	vec3 vNormal = GetViewNormal(vScreenPixel);

	//Two lights are added up in each value
	uvec4 vSumEven = uvec4(0u);
	uvec4 vSumOdd = uvec4(0u);
	uint lCount = 0u;
	for(int i = 0; i < 9; ++i)
	{
		ivec2 vStep = ivec2(i % 3, i / 3) - 1;
		ivec2 vSample = clamp(vPixel + vStep * 4, ivec2(0), gFrame.vShadowSize.xy - 1);
		ivec2 vSampleScreen = ShadowToScreen(vSample);
		if(IsSameSurface(vPos, vNormal, GetViewPos(vSampleScreen, GetDepth(vSampleScreen))) == false) continue;

		uvec4 vValue = imageLoad(gFilteredShadowMap, vSample);
		uint lWeight = uint((2 - abs(vStep.x)) * (2 - abs(vStep.y)));
		vSumEven += (vValue & 0x00FF00FFu) * lWeight;
		vSumOdd += ((vValue >> 8) & 0x00FF00FFu) * lWeight;
		lCount += lWeight;
	}
	if(lCount == 0u)
	{
		imageStore(gSmoothShadowMap, vPixel, vCenter);
		return;
	}

	uvec4 vEven = ((vSumEven & 0xFFFFu) + lCount / 2u) / lCount | (((vSumEven >> 16) + lCount / 2u) / lCount) << 16;
	uvec4 vOdd = ((vSumOdd & 0xFFFFu) + lCount / 2u) / lCount | (((vSumOdd >> 16) + lCount / 2u) / lCount) << 16;
	imageStore(gSmoothShadowMap, vPixel, vEven | (vOdd << 8));
}
)GLSL";

	//-----------------------------------------

	//Light that the haze in the air around flames sends to the camera. Only in a fourth of the resolution, since it has no fine details.
	//
	//Without shadows the sum along the view ray has an exact solution. For the shadows each pixel tests one point on the ray for each
	//flame. All 8x8 pixels use different points, and the filter puts them together.
	static const char *gpLightingFogPass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 23, rgba16f) writeonly uniform image2D gFogMap;	//w is the distance along the view direction

const float kHaze = 0.0045;			//How much of the light one meter of air sends to the camera
const float kFlameSizeSqr = 0.04;	//Keeps the middle of a flame from getting too bright
const float kMinLight = 0.00003;	//Less than this can not be seen
const float kFewRays = 4.0;			//About as many flames as get a ray in each pixel

//Spreads the 64 patterns so that any 8x8 pixels have one of each, and any 4x4 are spread out too
int GetPattern(ivec2 avPixel)
{
	const int vPattern[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
	const int vBlock[4] = int[4](0, 2, 3, 1);
	return vPattern[(avPixel.y & 3) * 4 + (avPixel.x & 3)] * 4 + vBlock[((avPixel.y >> 2) & 1) * 2 + ((avPixel.x >> 2) & 1)];
}

//The part of the view ray that a flame reaches: x is where it is closest, y the distance to the flame there, zw the angles to the ends
bool GetSegment(cLight aLight, vec3 avDir, float afLength, out vec4 avSegment)
{
	vec3 vToLight = aLight.vPosRadius.xyz - gFrame.vCameraPos.xyz;
	float fMiddle = dot(vToLight, avDir);
	float fDistSqr = max(dot(vToLight, vToLight) - fMiddle * fMiddle, 0.0);
	float fRadiusSqr = aLight.vPosRadius.w * aLight.vPosRadius.w;
	if(fDistSqr >= fRadiusSqr) return false;

	float fHalf = sqrt(fRadiusSqr - fDistSqr);
	float fStart = max(fMiddle - fHalf, 0.0);
	float fEnd = min(fMiddle + fHalf, afLength);
	if(fEnd <= fStart) return false;

	float fDist = sqrt(fDistSqr + kFlameSizeSqr);
	avSegment = vec4(fMiddle, fDist, atan((fStart - fMiddle) / fDist), atan((fEnd - fMiddle) / fDist));
	return true;
}

vec3 GetHaze(cLight aLight, vec4 avSegment, float afLength)
{
	//The light fades out at the radius. Where the ray is closest to the flame stands in for all of it.
	float fClosest = max(max(-avSegment.x, avSegment.x - afLength), 0.0);
	float fPart = (avSegment.y * avSegment.y - kFlameSizeSqr + fClosest * fClosest) / (aLight.vPosRadius.w * aLight.vPosRadius.w);
	float fEdge = max(1.0 - fPart * fPart, 0.0);
	return aLight.vDiffuse.rgb * (gFrame.vFarPlane.w * kHaze * fEdge * fEdge * (avSegment.w - avSegment.z) / avSegment.y);
}

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, imageSize(gFogMap)))) return;

	ivec2 vScreenPixel = min(vPixel * 4 + 2, gFrame.vScreen.xy - 1);
	float fDepth = GetDepth(vScreenPixel);
	if(fDepth <= 0.0001) fDepth = 1.0;		//Nothing there, the air goes on
	vec3 vViewPos = GetViewPos(vScreenPixel, fDepth);
	float fLength = length(vViewPos);
	vec3 vDir = mat3(gFrame.mtxInvView) * (vViewPos / fLength);

	////////////////////////////
	// Weak flames share rays, so first find out how much light there is
	float fTotal = 0.0;
	vec4 vSegment;
	for(int i = 0; i < gFrame.vProbeDims.w; ++i)
	{
		if(int(gvLights[i].vParams.y) != kLightType_Flame || GetSegment(gvLights[i], vDir, fLength, vSegment) == false) continue;
		vec3 vHaze = GetHaze(gvLights[i], vSegment, fLength);
		fTotal += max(vHaze.r, max(vHaze.g, vHaze.b));
	}

	vec3 vSum = vec3(0.0);
	int lPattern = GetPattern(vPixel);
	for(int i = 0; fTotal > kMinLight && i < gFrame.vProbeDims.w; ++i)
	{
		if(int(gvLights[i].vParams.y) != kLightType_Flame || GetSegment(gvLights[i], vDir, fLength, vSegment) == false) continue;
		vec3 vHaze = GetHaze(gvLights[i], vSegment, fLength);
		float fHaze = max(vHaze.r, max(vHaze.g, vHaze.b));

		//The brighter a flame the more pixels trace a ray to it. Those stand in for the ones that did not.
		float fChance = min(fHaze * kFewRays / fTotal, 1.0);
		if(fract((float(lPattern) + 0.5) / 64.0 + float(i) * 0.61803399) >= fChance) continue;

		//Points are closer together near the flame, just like the light is
		float fPoint = fract((float(lPattern) + 0.5) * 0.61803399 + float(i) * 0.38196601);
		float fDistance = vSegment.x + vSegment.y * tan(mix(vSegment.z, vSegment.w, fPoint));
		vec3 vPos = gFrame.vCameraPos.xyz + vDir * clamp(fDistance, 0.0, max(fLength - 0.05, 0.0));
		if(IsLightVisible(vPos, gvLights[i].vShadowSource.xyz, gvLights[i].vShadowSource.w)) vSum += vHaze / fChance;
	}
	imageStore(gFogMap, vPixel, vec4(vSum, -vViewPos.z));
}
)GLSL";

	//-----------------------------------------

	//Averages 8x8 pixels, that is all points on the view ray. Pixels at another distance count less.
	static const char *gpLightingFogFilterPass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 23, rgba16f) readonly uniform image2D gFogMap;
layout(binding = 24, rgba16f) writeonly uniform image2D gFilteredFogMap;

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	ivec2 vSize = imageSize(gFogMap);
	if(any(greaterThanEqual(vPixel, vSize))) return;

	float fDistance = imageLoad(gFogMap, vPixel).w;
	vec4 vSum = vec4(0.0);
	for(int y = -4; y < 4; ++y)
	for(int x = -4; x < 4; ++x)
	{
		vec4 vFog = imageLoad(gFogMap, clamp(vPixel + ivec2(x, y), ivec2(0), vSize - 1));
		float fDiff = (vFog.w - fDistance) / (0.2 + fDistance * 0.2);
		vSum += vec4(vFog.rgb, 1.0) / (1.0 + fDiff * fDiff * 4.0);
	}
	imageStore(gFilteredFogMap, vPixel, vec4(vSum.rgb / vSum.w, fDistance));
}
)GLSL";

	//-----------------------------------------

	//The probes are too far apart to know what is going on in a corner or under a table. So a few short rays are traced from what is on
	//the screen, in a fourth of the resolution. What they hit is lit like in the probe pass, and rays that hit nothing get the light
	//from the probes at their end.
	static const char *gpLightingGatherPass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 25, rgba16f) writeonly uniform image2D gGatherMap;

const int kRays = 2;
const float kGatherMaxT = 2.0;		//A bit more than the distance between two probes
const float kMaxLight = 2.0;		//More from a single ray is noise

//Spreads the 64 patterns so that any 8x8 pixels have one of each
int GetPattern(ivec2 avPixel)
{
	const int vPattern[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
	const int vBlock[4] = int[4](0, 2, 3, 1);
	return vPattern[(avPixel.y & 3) * 4 + (avPixel.x & 3)] * 4 + vBlock[((avPixel.y >> 2) & 1) * 2 + ((avPixel.x >> 2) & 1)];
}

//Light that comes from a direction, from the same numbers that give the light on a surface
vec3 GetProbeRadiance(vec3 avPos, vec3 avDir)
{
	vec3 vCoord = avPos / (gFrame.vProbeParams.x * vec3(gFrame.vProbeDims.xyz));
	vec4 vLight0 = textureLod(gProbe0, vCoord, 0.0);
	if(vLight0.w < 0.01) return vec3(0.0);
	vec3 vLight = textureLod(gProbeX, vCoord, 0.0).rgb * avDir.x + textureLod(gProbeY, vCoord, 0.0).rgb * avDir.y + textureLod(gProbeZ, vCoord, 0.0).rgb * avDir.z;
	return max((vLight0.rgb + vLight * 1.5) / vLight0.w, vec3(0.0));
}

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vGather.zw))) return;

	ivec2 vScreenPixel = GatherToScreen(vPixel);
	float fDepth = GetDepth(vScreenPixel);
	vec3 vViewPos = GetViewPos(vScreenPixel, fDepth);
	vec3 vPos = (gFrame.mtxInvView * vec4(vViewPos, 1.0)).xyz;
	float fFade = GetGridFade(vPos);
	if(fDepth <= 0.0001 || fFade <= 0.0)
	{
		imageStore(gGatherMap, vPixel, vec4(0.0));
		return;
	}

	vec3 vNormal = mat3(gFrame.mtxInvView) * GetViewNormal(vScreenPixel);
	vec3 vRayPos = vPos + vNormal * (0.03 - vViewPos.z * 0.001);
	vec3 vSide = normalize(abs(vNormal.y) < 0.9 ? cross(vNormal, vec3(0.0, 1.0, 0.0)) : cross(vNormal, vec3(1.0, 0.0, 0.0)));
	vec3 vUp = cross(vSide, vNormal);

	int lFrame = gFrame.vCounts.w & 1023;
	float fPattern = float(GetPattern(vPixel));
	glSeed = uint(vPixel.x) * 73856093u ^ uint(vPixel.y) * 19349663u ^ uint(lFrame) * 2654435761u;
	GetRandom();

	vec3 vSum = vec3(0.0);
	for(int i = 0; i < kRays; ++i)
	{
		//More rays where the surface faces, so that all count the same. Other directions in each pixel and frame.
		float fOut = fract((fPattern + 0.5) / 64.0 + float(lFrame) * 0.61803399 + float(i) * 0.5);
		float fAngle = 2.0 * kPi * fract(fPattern * 0.61803399 + float(lFrame) * 0.75487767 + float(i) * 0.25);
		vec3 vDir = normalize((vSide * cos(fAngle) + vUp * sin(fAngle)) * sqrt(fOut) + vNormal * sqrt(1.0 - fOut));

		cHit hit;
		if(TraceClosest(vRayPos, vDir, kGatherMaxT, kRayMask_Light, hit) == false)
		{
			vSum += GetProbeRadiance(vRayPos + vDir * kGatherMaxT, vDir);
			continue;
		}

		vec3 vHitNormal, vAlbedo;
		GetSurface(hit, vHitNormal, vAlbedo);
		if(dot(vHitNormal, vDir) > 0.0) continue;
		if(IsPhysical()) vAlbedo = ToLinear(vAlbedo);
		vSum += min(GetDirectLight(vRayPos + vDir * hit.fT, vHitNormal) * vAlbedo, vec3(kMaxLight));
	}
	imageStore(gGatherMap, vPixel, vec4(vSum * (fFade / float(kRays)), 1.0));
}
)GLSL";

	//-----------------------------------------

	//Averages the rays of many frames. The place in the last frame comes from the depth, and it must have had the same distance.
	static const char *gpLightingGatherTemporalPass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 25, rgba16f) readonly uniform image2D gGatherMap;
layout(binding = 26, rgba16f) readonly uniform image2D gOldLight;		//w is the number of frames in it
layout(binding = 27, rgba16f) writeonly uniform image2D gNewLight;
layout(binding = 28, r32f) readonly uniform image2D gOldDistance;
layout(binding = 29, r32f) writeonly uniform image2D gNewDistance;

const float kMaxFrames = 16.0;

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vGather.zw))) return;

	vec4 vNew = imageLoad(gGatherMap, vPixel);
	ivec2 vScreenPixel = GatherToScreen(vPixel);
	vec3 vViewPos = GetViewPos(vScreenPixel, GetDepth(vScreenPixel));
	vec4 vOld = vec4(0.0);
	float fWeight = 0.0;
	if(gFrame.vGather.y != 0 && vNew.w > 0.5)
	{
		vec3 vOldPos = (gFrame.mtxOldView * (gFrame.mtxInvView * vec4(vViewPos, 1.0))).xyz;
		if(vOldPos.z < -0.01)
		{
			vec2 vOldScreen = vOldPos.xy * gFrame.vOldFarPlane.z / (-vOldPos.z * gFrame.vOldFarPlane.xy) * 0.5 + 0.5;
			//Opposite of GatherToScreen
			vec2 vOldPixel = (vOldScreen * vec2(gFrame.vScreen.xy) - 2.5) / 4.0;
			ivec2 vBase = ivec2(floor(vOldPixel));
			vec2 vFrac = vOldPixel - vec2(vBase);
			//Surfaces that are seen from the side have very different distances in two pixels
			float fFacing = max(abs(dot(GetViewNormal(vScreenPixel), normalize(vViewPos))), 0.1);
			float fMaxDiff = -vOldPos.z * 0.02 / fFacing + 0.02;
			for(int i = 0; i < 4; ++i)
			{
				ivec2 vStep = ivec2(i & 1, i >> 1);
				ivec2 vSample = vBase + vStep;
				if(any(lessThan(vSample, ivec2(0))) || any(greaterThanEqual(vSample, gFrame.vGather.zw))) continue;
				if(abs(imageLoad(gOldDistance, vSample).r + vOldPos.z) > fMaxDiff) continue;

				vec2 vPart = mix(1.0 - vFrac, vFrac, vec2(vStep));
				vOld += imageLoad(gOldLight, vSample) * vPart.x * vPart.y;
				fWeight += vPart.x * vPart.y;
			}
		}
	}

	float fFrames = 1.0;
	vec3 vLight = vNew.rgb;
	if(fWeight > 0.05)
	{
		vOld /= fWeight;
		fFrames = min(vOld.w + 1.0, kMaxFrames);
		vLight = mix(vOld.rgb, vNew.rgb, 1.0 / fFrames);
	}
	imageStore(gNewLight, vPixel, vec4(vLight, fFrames));
	imageStore(gNewDistance, vPixel, vec4(-vViewPos.z));
}
)GLSL";

	//-----------------------------------------

	//Averages 8x8 pixels on the same surface
	static const char *gpLightingGatherFilterPass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 27, rgba16f) readonly uniform image2D gNewLight;
layout(binding = 30, rgba16f) writeonly uniform image2D gFilteredGatherMap;

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vGather.zw))) return;

	ivec2 vScreenPixel = GatherToScreen(vPixel);
	vec4 vCenter = imageLoad(gNewLight, vPixel);
	vec3 vPos = GetViewPos(vScreenPixel, GetDepth(vScreenPixel));
	vec3 vNormal = GetViewNormal(vScreenPixel);

	//Few frames have more noise, so look farther away
	int lStep = vCenter.w < 4.0 ? 2 : 1;
	vec4 vSum = vec4(vCenter.rgb, 1.0) * 0.01;
	for(int y = -4; y < 4; ++y)
	for(int x = -4; x < 4; ++x)
	{
		ivec2 vSample = clamp(vPixel + ivec2(x, y) * lStep, ivec2(0), gFrame.vGather.zw - 1);
		ivec2 vSampleScreen = GatherToScreen(vSample);
		if(IsSameSurface(vPos, vNormal, GetViewPos(vSampleScreen, GetDepth(vSampleScreen))) == false) continue;

		float fWeight = max(dot(vNormal, GetViewNormal(vSampleScreen)), 0.0);
		vSum += vec4(imageLoad(gNewLight, vSample).rgb, 1.0) * fWeight * fWeight * fWeight;
	}
	imageStore(gFilteredGatherMap, vPixel, vec4(vSum.rgb / vSum.w, 1.0));
}
)GLSL";

	//-----------------------------------------

	//Adds the indirect light and the shadow lights to the accumulation buffer, in full resolution
	static const char *gpLightingComposePass =
R"GLSL(
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 13, rgba8) readonly uniform image2D gDiffuseMap;
layout(binding = 16, rgba8) readonly uniform image2D gSpecularMap;
layout(binding = 17, rgba16f) uniform image2D gAccumBuffer;
layout(binding = 21, rgba32ui) readonly uniform uimage2D gShadowMap;
layout(binding = 20) uniform sampler1D gFalloffMap;
layout(binding = 24, rgba16f) readonly uniform image2D gFogMap;
layout(binding = 30, rgba16f) readonly uniform image2D gGatherMap;

//The four closest gathered pixels on the same surface. Normal maps have more details than those, and the difference comes from the probes.
vec3 GetGatheredLight(ivec2 avPixel, vec3 avViewPos, vec3 avViewNormal, vec3 avPos, vec3 avNormal, vec3 avToCamera)
{
	vec2 vGatherPos = (vec2(avPixel) - 2.0) / 4.0;
	ivec2 vBase = ivec2(floor(vGatherPos));
	vec2 vFrac = vGatherPos - vec2(vBase);
	vec4 vSum = vec4(0.0);
	vec3 vNormalSum = vec3(0.0);
	for(int i = 0; i < 4; ++i)
	{
		ivec2 vStep = ivec2(i & 1, i >> 1);
		ivec2 vSample = clamp(vBase + vStep, ivec2(0), gFrame.vGather.zw - 1);
		ivec2 vSampleScreen = GatherToScreen(vSample);
		vec3 vSampleNormal = GetViewNormal(vSampleScreen);
		vec2 vPart = mix(1.0 - vFrac, vFrac, vec2(vStep));
		float fWeight = (vPart.x * vPart.y + 0.001) * (0.01 + max(dot(avViewNormal, vSampleNormal), 0.0));
		if(IsSameSurface(avViewPos, avViewNormal, GetViewPos(vSampleScreen, GetDepth(vSampleScreen))) == false) fWeight *= 0.001;
		vSum += vec4(imageLoad(gGatherMap, vSample).rgb, 1.0) * fWeight;
		vNormalSum += vSampleNormal * fWeight;
	}
	vec3 vLight = vSum.rgb / vSum.w;
	vec3 vGatherNormal = mat3(gFrame.mtxInvView) * normalize(vNormalSum);
	if(dot(vGatherNormal, avNormal) > 0.999) return vLight;
	return max(vLight + GetIndirectLight(avPos, avNormal, avToCamera) - GetIndirectLight(avPos, vGatherNormal, avToCamera), vLight * 0.2);
}

//The shadow map pixels around a pixel and how much of each to use
void GetShadowSamples(ivec2 avPixel, vec3 avViewPos, vec3 avViewNormal, out uvec4 avShadows[4], out vec4 avWeights)
{
	if(gFrame.vScreen.z == 1)
	{
		for(int i = 0; i < 4; ++i) avShadows[i] = uvec4(0u);
		avShadows[0] = imageLoad(gShadowMap, avPixel);
		avWeights = vec4(1.0, 0.0, 0.0, 0.0);
		return;
	}

	vec2 vShadowPos = vec2(avPixel - gFrame.vScreen.z / 2) / float(gFrame.vScreen.z);
	ivec2 vBase = ivec2(floor(vShadowPos));
	vec2 vFrac = vShadowPos - vec2(vBase);
	avWeights = vec4((1.0 - vFrac.x) * (1.0 - vFrac.y), vFrac.x * (1.0 - vFrac.y), (1.0 - vFrac.x) * vFrac.y, vFrac.x * vFrac.y) + 0.001;
	for(int i = 0; i < 4; ++i)
	{
		ivec2 vSample = clamp(vBase + ivec2(i & 1, i >> 1), ivec2(0), gFrame.vShadowSize.xy - 1);
		ivec2 vSampleScreen = ShadowToScreen(vSample);
		avShadows[i] = imageLoad(gShadowMap, vSample);
		if(IsSameSurface(avViewPos, avViewNormal, GetViewPos(vSampleScreen, GetDepth(vSampleScreen))) == false) avWeights[i] *= 0.001;
	}
	avWeights /= avWeights.x + avWeights.y + avWeights.z + avWeights.w;
}

//The four closest pixels of the haze, mostly from those at the same distance
vec3 GetFog(ivec2 avPixel, float afDistance)
{
	if(gFrame.vFarPlane.w <= 0.0) return vec3(0.0);

	vec2 vFogPos = (vec2(avPixel) - 2.0) / 4.0;
	ivec2 vBase = ivec2(floor(vFogPos));
	vec2 vFrac = vFogPos - vec2(vBase);
	vec4 vSum = vec4(0.0);
	for(int i = 0; i < 4; ++i)
	{
		ivec2 vStep = ivec2(i & 1, i >> 1);
		vec4 vFog = imageLoad(gFogMap, clamp(vBase + vStep, ivec2(0), imageSize(gFogMap) - 1));
		vec2 vPart = mix(1.0 - vFrac, vFrac, vec2(vStep));
		float fDiff = (vFog.w - afDistance) / (0.2 + afDistance * 0.1);
		vSum += vec4(vFog.rgb, 1.0) * ((vPart.x * vPart.y + 0.001) / (1.0 + fDiff * fDiff * 16.0));
	}
	return vSum.rgb / vSum.w;
}

//The screen only has 8 bits, some noise hides the steps in dark gradients
void AddLight(ivec2 avPixel, vec3 avLight)
{
	float fDither = fract(52.9829189 * fract(dot(vec2(avPixel), vec2(0.06711056, 0.00583715)))) - 0.5;
	vec4 vAccum = imageLoad(gAccumBuffer, avPixel);
	vec3 vAdded = IsPhysical() ? pow(ToLinear(vAccum.rgb) + avLight, vec3(1.0 / 2.2)) - vAccum.rgb : avLight;
	vAccum.rgb += max(vAdded + fDither / 255.0, vec3(0.0));
	imageStore(gAccumBuffer, avPixel, vAccum);
}

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vScreen.xy))) return;

	float fDepth = GetDepth(vPixel);
	if(fDepth <= 0.0001)
	{
		//Only air
		if(gFrame.vFarPlane.w > 0.0) AddLight(vPixel, GetFog(vPixel, gFrame.vFarPlane.z));
		return;
	}

	vec3 vAlbedo = imageLoad(gDiffuseMap, vPixel).rgb;
	vec3 vViewPos = GetViewPos(vPixel, fDepth);
	vec3 vViewNormal = GetViewNormal(vPixel);
	vec3 vPos = (gFrame.mtxInvView * vec4(vViewPos, 1.0)).xyz;
	vec3 vNormal = mat3(gFrame.mtxInvView) * vViewNormal;
	vec3 vToCamera = normalize(gFrame.vCameraPos.xyz - vPos);

	const bool bPhysical = IsPhysical();
	vec3 vLinearAlbedo = ToLinear(vAlbedo);
	vec3 vIndirect = gFrame.vGather.x != 0 ? GetGatheredLight(vPixel, vViewPos, vViewNormal, vPos, vNormal, vToCamera) : GetIndirectLight(vPos, vNormal, vToCamera);
	vec3 vSum = (bPhysical ? vLinearAlbedo : vAlbedo) * vIndirect * gFrame.vProbeParams.z;

	////////////////////////////
	// Lights that the deferred renderer has skipped. Point lights look the same as there.
	if(gFrame.vProbeDims.w > 0)
	{
		vec2 vSpecular = gFrame.vShadowSize.w != 0 ? imageLoad(gSpecularMap, vPixel).xy : vec2(imageLoad(gNormalMap, vPixel).w, imageLoad(gDepthMap, vPixel).w);
		float fSpecularPower = exp2(vSpecular.y * 10.0) + 1.0;

		uvec4 vShadows[4];
		vec4 vWeights;
		if(gFrame.vCounts.x > 0) GetShadowSamples(vPixel, vViewPos, vViewNormal, vShadows, vWeights);

		for(int i = 0; i < gFrame.vProbeDims.w; ++i)
		{
			cLight light = gvLights[i];
			vec3 vToLight = light.vPosRadius.xyz - vPos;
			float fDistSqr = dot(vToLight, vToLight);
			float fRadiusSqr = light.vPosRadius.w * light.vPosRadius.w;
			if(fDistSqr >= fRadiusSqr) continue;
			vToLight *= inversesqrt(max(fDistSqr, 1e-8));

			const bool bFlame = int(light.vParams.y) == kLightType_Flame;
			float fLight = bFlame ? GetFlameFalloff(fDistSqr, light.vPosRadius.w) : textureLod(gFalloffMap, fDistSqr / fRadiusSqr, 0.0).r;
			if(i < gFrame.vCounts.x)
			{
				float fVisible = 0.0;
				for(int j = 0; j < 4; ++j) fVisible += float((vShadows[j][i >> 2] >> ((i & 3) * 8)) & 255u) * vWeights[j];
				float fStrength = bFlame ? light.vParams.z * GetFlameShadowStrength(light.vDiffuse.rgb * fLight) : light.vParams.z;
				fLight *= mix(1.0, fVisible / 255.0, fStrength);
			}
			if(fLight <= 0.0001) continue;

			float fDiffuse = max(dot(vNormal, vToLight), 0.0);
			vec3 vHalf = normalize(vToLight + vToCamera);
			float fSpecular = light.vDiffuse.a * vSpecular.x * pow(clamp(dot(vHalf, vNormal), 0.0, 1.0), fSpecularPower);
			if(bFlame)
			{
				vSum += light.vDiffuse.rgb * (vLinearAlbedo * fDiffuse + pow(fSpecular, 2.2)) * fLight;
				continue;
			}

			vec3 vLight = light.vDiffuse.rgb * (vAlbedo * fDiffuse + fSpecular) * fLight;
			vSum += bPhysical ? ToLinear(vLight) : vLight;
		}
	}

	AddLight(vPixel, vSum + GetFog(vPixel, -vViewPos.z));
}
)GLSL";

	//-----------------------------------------

};
#endif // HPL_VULKAN_LIGHTING_SHADERS_H
