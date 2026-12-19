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

	//Push constants shared by the GI passes:
	//baseCell.xyz grid base cell, grid.x spacing, grid.yzw dims,
	//params.x ray count, params.y update stride, params.z update offset, params.w GI intensity,
	//counts.x dynamic triangle count (0 when there is no dynamic geometry buffer),
	//counts.y gather resolution scale (low-res GI is 1/scale of the screen).

	//Software BVH traversal probe update
	static const char *gpLightingProbeSoftware =
	R"GLSL(#version 450
layout(local_size_x = 64) in;
struct Light { vec4 posRadius; vec4 dirHalfAngle; vec4 diffuse; vec4 params; vec4 boxExtents; };
struct Node { float mvMin[3]; int mlLeft; float mvMax[3]; int mlRight; int mlTriangleCount; int mlPad[3]; };
struct Tri { vec4 mvP0; vec4 mvP1; vec4 mvP2; };
struct Probe { vec4 c0; vec4 c1x; vec4 c1y; vec4 c1z; };
layout(std430, set = 0, binding = 0) readonly buffer Lights { Light lights[]; } gLights;
layout(std430, set = 0, binding = 1) readonly buffer FrameData {
	float mvView[16]; float mvProjection[16]; float mfNear; float mfFar;
	int mlWidth; int mlHeight; int mlLightCount; int mlPad0; int mlPad1; int mlPad2;
	float mvInvView[16]; vec4 mvCameraPos;
} gFrame;
layout(std430, set = 0, binding = 2) readonly buffer Nodes { Node nodes[]; } gNodes;
layout(std430, set = 0, binding = 3) readonly buffer Tris { Tri tris[]; } gTris;
layout(std430, set = 0, binding = 4) readonly buffer DynNodes { Node nodes[]; } gDynNodes;
layout(std430, set = 0, binding = 5) readonly buffer DynTris { Tri tris[]; } gDynTris;
layout(std430, set = 0, binding = 6) writeonly buffer Probes { Probe probes[]; } gProbes;
layout(rgba16f, set = 0, binding = 7) writeonly uniform image3D gProbeC0;
layout(rgba16f, set = 0, binding = 8) writeonly uniform image3D gProbeC1X;
layout(rgba16f, set = 0, binding = 9) writeonly uniform image3D gProbeC1Y;
layout(rgba16f, set = 0, binding = 10) writeonly uniform image3D gProbeC1Z;
layout(push_constant) uniform Push { ivec4 baseCell; vec4 grid; vec4 params; ivec4 counts; } pc;
const float kRayTMin = 0.02;
const float kRayTMax = 30.0;

bool TraceScene(vec3 origin, vec3 dir, float tmax, out float hitT, out int hitBuf, out int hitTri)
{
	vec3 invDir;
	invDir.x = abs(dir.x) > 1e-8 ? 1.0 / dir.x : (dir.x >= 0.0 ? 1e12 : -1e12);
	invDir.y = abs(dir.y) > 1e-8 ? 1.0 / dir.y : (dir.y >= 0.0 ? 1e12 : -1e12);
	invDir.z = abs(dir.z) > 1e-8 ? 1.0 / dir.z : (dir.z >= 0.0 ? 1e12 : -1e12);
	float bestT = tmax;
	int bestTri = -1;
	int bestBuf = 0;
	for(int pass = 0; pass < 2; ++pass)
	{
		if(pass == 1 && pc.counts.x <= 0) break;
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		while(sp > 0)
		{
			int nodeIdx = stack[--sp];
			Node n = (pass == 0) ? gNodes.nodes[nodeIdx] : gDynNodes.nodes[nodeIdx];
			vec3 vMin = vec3(n.mvMin[0], n.mvMin[1], n.mvMin[2]);
			vec3 vMax = vec3(n.mvMax[0], n.mvMax[1], n.mvMax[2]);
			vec3 t0 = (vMin - origin) * invDir;
			vec3 t1 = (vMax - origin) * invDir;
			vec3 tsmall = min(t0, t1);
			vec3 tbig = max(t0, t1);
			float tNear = max(max(tsmall.x, tsmall.y), max(tsmall.z, kRayTMin));
			float tFar = min(min(tbig.x, tbig.y), min(tbig.z, bestT));
			if(tFar < tNear) continue;
			if(n.mlTriangleCount > 0)
			{
				for(int i = 0; i < n.mlTriangleCount; ++i)
				{
					int ti = n.mlLeft + i;
					Tri tri = (pass == 0) ? gTris.tris[ti] : gDynTris.tris[ti];
					vec3 p0 = tri.mvP0.xyz;
					vec3 p1 = tri.mvP1.xyz;
					vec3 p2 = tri.mvP2.xyz;
					vec3 e1 = p1 - p0;
					vec3 e2 = p2 - p0;
					vec3 pv = cross(dir, e2);
					float det = dot(e1, pv);
					if(abs(det) < 1e-8) continue;
					float invDet = 1.0 / det;
					vec3 tv = origin - p0;
					float u = dot(tv, pv) * invDet;
					if(u < 0.0 || u > 1.0) continue;
					vec3 qv = cross(tv, e1);
					float v = dot(dir, qv) * invDet;
					if(v < 0.0 || u + v > 1.0) continue;
					float t = dot(e2, qv) * invDet;
					if(t > kRayTMin && t < bestT) { bestT = t; bestTri = ti; bestBuf = pass; }
				}
			}
			else
			{
				if(sp < 62) { stack[sp++] = n.mlRight; stack[sp++] = n.mlLeft; }
			}
		}
	}
	hitT = bestT;
	hitBuf = bestBuf;
	hitTri = bestTri;
	return bestTri >= 0;
}

vec3 ShadeDirect(vec3 hitPos, vec3 hitNormal)
{
	vec3 sum = vec3(0.0);
	float w1 = 0.0;
	float w2 = 0.0;
	vec3 c1 = vec3(0.0);
	vec3 c2 = vec3(0.0);
	vec3 p1 = vec3(0.0);
	vec3 p2 = vec3(0.0);
	bool has1 = false;
	bool has2 = false;
	int count = gFrame.mlLightCount;
	for(int i = 0; i < count; ++i)
	{
		Light light = gLights.lights[i];
		float radius = light.posRadius.w;
		if(radius <= 0.0001) continue;
		int type = int(light.params.y + 0.5);
		if(type == 3) continue;
		if(type == 2)
		{
			vec3 halfExt = light.boxExtents.xyz * 0.5;
			vec3 db = abs(hitPos - light.posRadius.xyz) - halfExt;
			if(max(max(db.x, db.y), db.z) <= 0.0) sum += light.diffuse.rgb;
			continue;
		}
		vec3 toLight = light.posRadius.xyz - hitPos;
		float d2 = dot(toLight, toLight);
		float r2 = radius * radius;
		if(d2 >= r2) continue;
		float d = sqrt(d2);
		if(d < 0.0001) continue;
		vec3 ldir = toLight / d;
		float ndotl = max(dot(hitNormal, ldir), 0.0);
		if(ndotl <= 0.0) continue;
		float atten = 1.0 - d2 / r2;
		atten = atten * atten;
		if(type == 1)
		{
			float cosHalf = light.dirHalfAngle.w;
			if(cosHalf > -0.5 && cosHalf < 0.9999)
			{
				vec3 spotDir = normalize(light.dirHalfAngle.xyz);
				float cone = dot(-ldir, spotDir);
				float edge = clamp((cone - cosHalf) / max(1.0 - cosHalf, 0.0001), 0.0, 1.0);
				atten *= edge * edge;
			}
		}
		vec3 contrib = light.diffuse.rgb * (ndotl * atten);
		if(dot(contrib, contrib) <= 1e-10) continue;
		sum += contrib;
		if(light.params.z > 0.5)
		{
			float w = dot(contrib, vec3(0.299, 0.587, 0.114));
			if(w > w1)
			{
				w2 = w1; c2 = c1; p2 = p1; has2 = has1;
				w1 = w; c1 = contrib; p1 = light.posRadius.xyz; has1 = true;
			}
			else if(w > w2)
			{
				w2 = w; c2 = contrib; p2 = light.posRadius.xyz; has2 = true;
			}
		}
	}
	vec3 shadowOrigin = hitPos + hitNormal * 0.03;
	if(has1)
	{
		vec3 toL = p1 - shadowOrigin;
		float dist = length(toL);
		if(dist > 0.01)
		{
			float st;
			int sbuf;
			int stri;
			if(TraceScene(shadowOrigin, toL / dist, dist - 0.05, st, sbuf, stri)) sum -= c1;
		}
	}
	if(has2)
	{
		vec3 toL = p2 - shadowOrigin;
		float dist = length(toL);
		if(dist > 0.01)
		{
			float st;
			int sbuf;
			int stri;
			if(TraceScene(shadowOrigin, toL / dist, dist - 0.05, st, sbuf, stri)) sum -= c2;
		}
	}
	return max(sum, vec3(0.0));
}

void main()
{
	uint idx = gl_GlobalInvocationID.x;
	ivec3 dims = ivec3(int(pc.grid.y + 0.5), int(pc.grid.z + 0.5), int(pc.grid.w + 0.5));
	int total = dims.x * dims.y * dims.z;
	if(idx >= uint(total)) return;
	int stride = max(1, int(pc.params.y + 0.5));
	int offset = int(pc.params.z + 0.5);
	if((int(idx) % stride) != offset) return;
	int rayCount = max(1, int(pc.params.x + 0.5));
	int ix = int(idx) % dims.x;
	int iy = (int(idx) / dims.x) % dims.y;
	int iz = int(idx) / (dims.x * dims.y);
	vec3 probePos = (vec3(pc.baseCell.xyz + ivec3(ix, iy, iz)) + 0.5) * pc.grid.x;
	float probeRand = fract(sin(float(idx) * 12.9898 + 78.233) * 43758.5453);
	vec3 c0 = vec3(0.0);
	vec3 c1x = vec3(0.0);
	vec3 c1y = vec3(0.0);
	vec3 c1z = vec3(0.0);
	for(int r = 0; r < rayCount; ++r)
	{
		float u = (float(r) + 0.5) / float(rayCount);
		float z = 1.0 - 2.0 * u;
		float phi = float(r) * 2.39996323 + probeRand * 6.2831853;
		float rad = sqrt(max(0.0, 1.0 - z * z));
		vec3 dir = vec3(rad * cos(phi), z, rad * sin(phi));
		float hitT = 0.0;
		int hitBuf = 0;
		int hitTri = -1;
		if(TraceScene(probePos, dir, kRayTMax, hitT, hitBuf, hitTri))
		{
			Tri tri = (hitBuf == 0) ? gTris.tris[hitTri] : gDynTris.tris[hitTri];
			vec3 p0 = tri.mvP0.xyz;
			vec3 p1 = tri.mvP1.xyz;
			vec3 p2 = tri.mvP2.xyz;
			vec3 n = cross(p1 - p0, p2 - p0);
			float nlen = length(n);
			if(nlen > 1e-8)
			{
				n /= nlen;
				if(dot(n, dir) > 0.0) n = -n;
				vec3 hitPos = probePos + dir * hitT;
				vec3 triAlbedo = vec3(tri.mvP0.w, tri.mvP1.w, tri.mvP2.w);
				if(dot(triAlbedo, triAlbedo) < 1e-6) triAlbedo = vec3(0.8);
				vec3 radiance = ShadeDirect(hitPos, n) * triAlbedo;
				c0 += radiance * 0.282095;
				c1x += radiance * (0.488603 * dir.x);
				c1y += radiance * (0.488603 * dir.y);
				c1z += radiance * (0.488603 * dir.z);
			}
		}
	}
	float shNorm = 12.5663706 / float(rayCount);
	Probe p;
	p.c0 = vec4(c0 * shNorm, 1.0);
	p.c1x = vec4(c1x * shNorm, 0.0);
	p.c1y = vec4(c1y * shNorm, 0.0);
	p.c1z = vec4(c1z * shNorm, 0.0);
	gProbes.probes[idx] = p;
	ivec3 pcoord = ivec3(ix, iy, iz);
	imageStore(gProbeC0, pcoord, p.c0);
	imageStore(gProbeC1X, pcoord, p.c1x);
	imageStore(gProbeC1Y, pcoord, p.c1y);
	imageStore(gProbeC1Z, pcoord, p.c1z);
})GLSL";

	//Hardware ray query probe update
	static const char *gpLightingProbeHardware =
	R"GLSL(#version 460
#extension GL_EXT_ray_query : require
layout(local_size_x = 64) in;
struct Light { vec4 posRadius; vec4 dirHalfAngle; vec4 diffuse; vec4 params; vec4 boxExtents; };
struct Tri { vec4 mvP0; vec4 mvP1; vec4 mvP2; };
struct Probe { vec4 c0; vec4 c1x; vec4 c1y; vec4 c1z; };
layout(std430, set = 0, binding = 0) readonly buffer Lights { Light lights[]; } gLights;
layout(std430, set = 0, binding = 1) readonly buffer FrameData {
	float mvView[16]; float mvProjection[16]; float mfNear; float mfFar;
	int mlWidth; int mlHeight; int mlLightCount; int mlPad0; int mlPad1; int mlPad2;
	float mvInvView[16]; vec4 mvCameraPos;
} gFrame;
layout(std430, set = 0, binding = 2) readonly buffer Tris { Tri tris[]; } gTris;
layout(set = 0, binding = 3) uniform accelerationStructureEXT gTopLevel;
layout(std430, set = 0, binding = 4) readonly buffer DynTris { Tri tris[]; } gDynTris;
layout(std430, set = 0, binding = 5) writeonly buffer Probes { Probe probes[]; } gProbes;
layout(rgba16f, set = 0, binding = 6) writeonly uniform image3D gProbeC0;
layout(rgba16f, set = 0, binding = 7) writeonly uniform image3D gProbeC1X;
layout(rgba16f, set = 0, binding = 8) writeonly uniform image3D gProbeC1Y;
layout(rgba16f, set = 0, binding = 9) writeonly uniform image3D gProbeC1Z;
layout(push_constant) uniform Push { ivec4 baseCell; vec4 grid; vec4 params; ivec4 counts; } pc;
const float kRayTMin = 0.02;
const float kRayTMax = 30.0;

bool TraceScene(vec3 origin, vec3 dir, float tmax, out float hitT, out int hitBuf, out int hitTri)
{
	rayQueryEXT rq;
	rayQueryInitializeEXT(rq, gTopLevel, gl_RayFlagsOpaqueEXT, 0xFF, origin, kRayTMin, dir, tmax);
	while(rayQueryProceedEXT(rq)) {}
	if(rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionTriangleEXT) return false;
	hitT = rayQueryGetIntersectionTEXT(rq, true);
	hitBuf = int(rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true));
	hitTri = int(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
	return true;
}

vec3 ShadeDirect(vec3 hitPos, vec3 hitNormal)
{
	vec3 sum = vec3(0.0);
	float w1 = 0.0;
	float w2 = 0.0;
	vec3 c1 = vec3(0.0);
	vec3 c2 = vec3(0.0);
	vec3 p1 = vec3(0.0);
	vec3 p2 = vec3(0.0);
	bool has1 = false;
	bool has2 = false;
	int count = gFrame.mlLightCount;
	for(int i = 0; i < count; ++i)
	{
		Light light = gLights.lights[i];
		float radius = light.posRadius.w;
		if(radius <= 0.0001) continue;
		int type = int(light.params.y + 0.5);
		if(type == 3) continue;
		if(type == 2)
		{
			vec3 halfExt = light.boxExtents.xyz * 0.5;
			vec3 db = abs(hitPos - light.posRadius.xyz) - halfExt;
			if(max(max(db.x, db.y), db.z) <= 0.0) sum += light.diffuse.rgb;
			continue;
		}
		vec3 toLight = light.posRadius.xyz - hitPos;
		float d2 = dot(toLight, toLight);
		float r2 = radius * radius;
		if(d2 >= r2) continue;
		float d = sqrt(d2);
		if(d < 0.0001) continue;
		vec3 ldir = toLight / d;
		float ndotl = max(dot(hitNormal, ldir), 0.0);
		if(ndotl <= 0.0) continue;
		float atten = 1.0 - d2 / r2;
		atten = atten * atten;
		if(type == 1)
		{
			float cosHalf = light.dirHalfAngle.w;
			if(cosHalf > -0.5 && cosHalf < 0.9999)
			{
				vec3 spotDir = normalize(light.dirHalfAngle.xyz);
				float cone = dot(-ldir, spotDir);
				float edge = clamp((cone - cosHalf) / max(1.0 - cosHalf, 0.0001), 0.0, 1.0);
				atten *= edge * edge;
			}
		}
		vec3 contrib = light.diffuse.rgb * (ndotl * atten);
		if(dot(contrib, contrib) <= 1e-10) continue;
		sum += contrib;
		if(light.params.z > 0.5)
		{
			float w = dot(contrib, vec3(0.299, 0.587, 0.114));
			if(w > w1)
			{
				w2 = w1; c2 = c1; p2 = p1; has2 = has1;
				w1 = w; c1 = contrib; p1 = light.posRadius.xyz; has1 = true;
			}
			else if(w > w2)
			{
				w2 = w; c2 = contrib; p2 = light.posRadius.xyz; has2 = true;
			}
		}
	}
	vec3 shadowOrigin = hitPos + hitNormal * 0.03;
	if(has1)
	{
		vec3 toL = p1 - shadowOrigin;
		float dist = length(toL);
		if(dist > 0.01)
		{
			float st;
			int sbuf;
			int stri;
			if(TraceScene(shadowOrigin, toL / dist, dist - 0.05, st, sbuf, stri)) sum -= c1;
		}
	}
	if(has2)
	{
		vec3 toL = p2 - shadowOrigin;
		float dist = length(toL);
		if(dist > 0.01)
		{
			float st;
			int sbuf;
			int stri;
			if(TraceScene(shadowOrigin, toL / dist, dist - 0.05, st, sbuf, stri)) sum -= c2;
		}
	}
	return max(sum, vec3(0.0));
}

void main()
{
	uint idx = gl_GlobalInvocationID.x;
	ivec3 dims = ivec3(int(pc.grid.y + 0.5), int(pc.grid.z + 0.5), int(pc.grid.w + 0.5));
	int total = dims.x * dims.y * dims.z;
	if(idx >= uint(total)) return;
	int stride = max(1, int(pc.params.y + 0.5));
	int offset = int(pc.params.z + 0.5);
	if((int(idx) % stride) != offset) return;
	int rayCount = max(1, int(pc.params.x + 0.5));
	int ix = int(idx) % dims.x;
	int iy = (int(idx) / dims.x) % dims.y;
	int iz = int(idx) / (dims.x * dims.y);
	vec3 probePos = (vec3(pc.baseCell.xyz + ivec3(ix, iy, iz)) + 0.5) * pc.grid.x;
	float probeRand = fract(sin(float(idx) * 12.9898 + 78.233) * 43758.5453);
	vec3 c0 = vec3(0.0);
	vec3 c1x = vec3(0.0);
	vec3 c1y = vec3(0.0);
	vec3 c1z = vec3(0.0);
	for(int r = 0; r < rayCount; ++r)
	{
		float u = (float(r) + 0.5) / float(rayCount);
		float z = 1.0 - 2.0 * u;
		float phi = float(r) * 2.39996323 + probeRand * 6.2831853;
		float rad = sqrt(max(0.0, 1.0 - z * z));
		vec3 dir = vec3(rad * cos(phi), z, rad * sin(phi));
		float hitT = 0.0;
		int hitBuf = 0;
		int hitTri = -1;
		if(TraceScene(probePos, dir, kRayTMax, hitT, hitBuf, hitTri))
		{
			Tri tri = (hitBuf == 0) ? gTris.tris[hitTri] : gDynTris.tris[hitTri];
			vec3 p0 = tri.mvP0.xyz;
			vec3 p1 = tri.mvP1.xyz;
			vec3 p2 = tri.mvP2.xyz;
			vec3 n = cross(p1 - p0, p2 - p0);
			float nlen = length(n);
			if(nlen > 1e-8)
			{
				n /= nlen;
				if(dot(n, dir) > 0.0) n = -n;
				vec3 hitPos = probePos + dir * hitT;
				vec3 triAlbedo = vec3(tri.mvP0.w, tri.mvP1.w, tri.mvP2.w);
				if(dot(triAlbedo, triAlbedo) < 1e-6) triAlbedo = vec3(0.8);
				vec3 radiance = ShadeDirect(hitPos, n) * triAlbedo;
				c0 += radiance * 0.282095;
				c1x += radiance * (0.488603 * dir.x);
				c1y += radiance * (0.488603 * dir.y);
				c1z += radiance * (0.488603 * dir.z);
			}
		}
	}
	float shNorm = 12.5663706 / float(rayCount);
	Probe p;
	p.c0 = vec4(c0 * shNorm, 1.0);
	p.c1x = vec4(c1x * shNorm, 0.0);
	p.c1y = vec4(c1y * shNorm, 0.0);
	p.c1z = vec4(c1z * shNorm, 0.0);
	gProbes.probes[idx] = p;
	ivec3 pcoord = ivec3(ix, iy, iz);
	imageStore(gProbeC0, pcoord, p.c0);
	imageStore(gProbeC1X, pcoord, p.c1x);
	imageStore(gProbeC1Y, pcoord, p.c1y);
	imageStore(gProbeC1Z, pcoord, p.c1z);
})GLSL";

	//Low resolution screen-space gather of the probe field into an RGBA16F buffer
	//(rgb = indirect diffuse, a = normalized linear depth for the bilateral upsample).
	static const char *gpLightingGather =
	R"GLSL(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, set = 0, binding = 0) readonly buffer FrameData {
	float mvView[16]; float mvProjection[16]; float mfNear; float mfFar;
	int mlWidth; int mlHeight; int mlLightCount; int mlPad0; int mlPad1; int mlPad2;
	float mvInvView[16]; vec4 mvCameraPos;
} gFrame;
layout(set = 0, binding = 1) uniform sampler3D gProbeC0;
layout(set = 0, binding = 2) uniform sampler3D gProbeC1X;
layout(set = 0, binding = 3) uniform sampler3D gProbeC1Y;
layout(set = 0, binding = 4) uniform sampler3D gProbeC1Z;
layout(set = 0, binding = 5, rgba8) readonly uniform image2D gDiffuseTex;
layout(set = 0, binding = 6, rgba8) readonly uniform image2D gNormalTex;
layout(set = 0, binding = 7, rgba8) readonly uniform image2D gDepthTex;
layout(set = 0, binding = 8, rgba16f) writeonly uniform image2D gGiOut;
layout(push_constant) uniform Push { ivec4 baseCell; vec4 grid; vec4 params; ivec4 counts; } pc;
const float kPi = 3.14159265;

vec3 MulPoint(float m[16], vec3 p)
{
	vec4 v = vec4(p, 1.0);
	return vec3(dot(vec4(m[0], m[1], m[2], m[3]), v),
				dot(vec4(m[4], m[5], m[6], m[7]), v),
				dot(vec4(m[8], m[9], m[10], m[11]), v));
}
vec3 MulDir(float m[16], vec3 d)
{
	vec4 v = vec4(d, 0.0);
	return vec3(dot(vec4(m[0], m[1], m[2], m[3]), v),
				dot(vec4(m[4], m[5], m[6], m[7]), v),
				dot(vec4(m[8], m[9], m[10], m[11]), v));
}
void main()
{
	ivec2 lowPx = ivec2(gl_GlobalInvocationID.xy);
	ivec2 fullSize = ivec2(gFrame.mlWidth, gFrame.mlHeight);
	int scale = max(1, pc.counts.y);
	ivec2 lowSize = ivec2((gFrame.mlWidth + scale - 1) / scale, (gFrame.mlHeight + scale - 1) / scale);
	if(lowPx.x >= lowSize.x || lowPx.y >= lowSize.y) return;

	ivec2 px = clamp(ivec2((vec2(lowPx) + 0.5) * float(scale)), ivec2(0), fullSize - 1);
	vec4 diff = imageLoad(gDiffuseTex, px);
	vec4 normalEnc = imageLoad(gNormalTex, px);
	vec4 depthPacked = imageLoad(gDepthTex, px);

	float fDepthNorm = dot(depthPacked.rgb, vec3(1.0, 1.0 / 255.0, 1.0 / (255.0 * 255.0)));
	if(fDepthNorm <= 0.0001)
	{
		imageStore(gGiOut, lowPx, vec4(0.0, 0.0, 0.0, fDepthNorm));
		return;
	}

	vec3 viewNormal = normalize(normalEnc.rgb * 2.0 - 1.0);
	vec2 ndc = (vec2(px) + 0.5) / vec2(float(gFrame.mlWidth), float(gFrame.mlHeight)) * 2.0 - 1.0;
	float farPlane = gFrame.mfFar;
	float p00 = gFrame.mvProjection[0];
	float p11 = gFrame.mvProjection[5];
	vec3 indirect = vec3(0.0);
	if(abs(p00) >= 1e-8 && abs(p11) >= 1e-8)
	{
		vec3 farPos = vec3(ndc.x * farPlane / p00, ndc.y * farPlane / p11, -farPlane);
		vec3 viewPos = farPos * fDepthNorm;
		vec3 worldPos = MulPoint(gFrame.mvInvView, viewPos);
		vec3 worldNormal = normalize(MulDir(gFrame.mvInvView, viewNormal));

		vec3 dims = pc.grid.yzw;
		vec3 uvw = (worldPos / pc.grid.x - vec3(pc.baseCell.xyz)) / dims;
		if(all(greaterThanEqual(uvw, vec3(0.0))) && all(lessThanEqual(uvw, vec3(1.0))))
		{
			vec3 c0 = textureLod(gProbeC0, uvw, 0.0).rgb;
			vec3 c1x = textureLod(gProbeC1X, uvw, 0.0).rgb;
			vec3 c1y = textureLod(gProbeC1Y, uvw, 0.0).rgb;
			vec3 c1z = textureLod(gProbeC1Z, uvw, 0.0).rgb;
			vec3 e = 0.8862269 * c0 + 1.0233267 * (c1x * worldNormal.x + c1y * worldNormal.y + c1z * worldNormal.z);
			e = max(e, vec3(0.0));
			vec3 albedo = max(diff.rgb, vec3(0.0));
			indirect = albedo * e * (pc.params.w / kPi);
			if(any(isnan(indirect)) || any(isinf(indirect))) indirect = vec3(0.0);
		}
	}
	imageStore(gGiOut, lowPx, vec4(indirect, fDepthNorm));
})GLSL";

	//Full resolution bilateral upsample of the low resolution indirect buffer into the
	//accumulation buffer (depth-aware joint bilateral filter).
	static const char *gpLightingUpsample =
	R"GLSL(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0, rgba16f) readonly uniform image2D gGiIn;
layout(set = 0, binding = 1, rgba8) readonly uniform image2D gDepthTex;
layout(set = 0, binding = 2, rgba8) uniform image2D gAccumTex;
layout(push_constant) uniform Push { ivec4 dims; int scale; } pc;

float UnpackDepth(vec4 packed)
{
	return dot(packed.rgb, vec3(1.0, 1.0 / 255.0, 1.0 / (255.0 * 255.0)));
}
void main()
{
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	ivec2 fullSize = ivec2(pc.dims.x, pc.dims.y);
	ivec2 lowSize = ivec2(pc.dims.z, pc.dims.w);
	if(px.x >= fullSize.x || px.y >= fullSize.y) return;

	float centerDepth = UnpackDepth(imageLoad(gDepthTex, px));
	if(centerDepth <= 0.0001) return;

	float scale = float(max(1, pc.scale));
	vec2 lcoord = (vec2(px) + 0.5) / scale - 0.5;
	ivec2 base = ivec2(floor(lcoord));
	vec2 f = lcoord - vec2(base);

	vec3 sum = vec3(0.0);
	float wsum = 0.0;
	for(int c = 0; c < 4; ++c)
	{
		int cx = c & 1;
		int cy = (c >> 1) & 1;
		ivec2 lp = clamp(base + ivec2(cx, cy), ivec2(0), lowSize - 1);
		vec4 gi = imageLoad(gGiIn, lp);
		if(gi.a <= 0.0001) continue;
		float w = (cx > 0 ? f.x : 1.0 - f.x) * (cy > 0 ? f.y : 1.0 - f.y);
		w *= 1.0 / (1.0 + abs(gi.a - centerDepth) * 128.0);
		sum += gi.rgb * w;
		wsum += w;
	}
	if(wsum <= 0.00001) return;
	vec3 indirect = sum / wsum;

	vec4 accum = imageLoad(gAccumTex, px);
	accum.rgb += indirect;
	imageStore(gAccumTex, px, accum);
})GLSL";

	//Ray traced point light direct shadows for the lights taken over from the raster deferred pass.
	//Only point lights with the default linear falloff and no gobo are handled (candles, torches).
	static const char *gpLightingDirectPointShadows =
	R"GLSL(#version 460
#extension GL_EXT_ray_query : require
layout(local_size_x = 8, local_size_y = 8) in;
struct Light { vec4 posRadius; vec4 dirHalfAngle; vec4 diffuse; vec4 params; vec4 boxExtents; };
layout(std430, set = 0, binding = 0) readonly buffer FrameData {
	float mvView[16]; float mvProjection[16]; float mfNear; float mfFar;
	int mlWidth; int mlHeight; int mlLightCount; int mlPad0; int mlPad1; int mlPad2;
	float mvInvView[16]; vec4 mvCameraPos;
} gFrame;
layout(std430, set = 0, binding = 1) readonly buffer Lights { Light lights[]; } gLights;
layout(set = 0, binding = 2, rgba8) readonly uniform image2D gDiffuseTex;
layout(set = 0, binding = 3, rgba8) readonly uniform image2D gNormalTex;
layout(set = 0, binding = 4, rgba8) readonly uniform image2D gDepthTex;
layout(set = 0, binding = 5, rgba8) readonly uniform image2D gSpecTex;
layout(set = 0, binding = 6, rgba8) uniform image2D gAccumTex;
layout(set = 0, binding = 7) uniform accelerationStructureEXT gTopLevel;
layout(set = 0, binding = 8) uniform sampler1D gFalloff;
layout(push_constant) uniform Push { int mlDynTriCount; int mlMaskScale; int mlWidth; int mlHeight; int mlUseExtra; int mlPad[3]; } pc;

vec3 MulPoint(float m[16], vec3 p)
{
	vec4 v = vec4(p, 1.0);
	return vec3(dot(vec4(m[0], m[1], m[2], m[3]), v),
				dot(vec4(m[4], m[5], m[6], m[7]), v),
				dot(vec4(m[8], m[9], m[10], m[11]), v));
}
vec3 MulDir(float m[16], vec3 d)
{
	vec4 v = vec4(d, 0.0);
	return vec3(dot(vec4(m[0], m[1], m[2], m[3]), v),
				dot(vec4(m[4], m[5], m[6], m[7]), v),
				dot(vec4(m[8], m[9], m[10], m[11]), v));
}
float UnpackDepth(vec4 packed)
{
	return dot(packed.rgb, vec3(1.0, 1.0 / 255.0, 1.0 / (255.0 * 255.0)));
}
void main()
{
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if(px.x >= gFrame.mlWidth || px.y >= gFrame.mlHeight) return;

	vec4 diff = imageLoad(gDiffuseTex, px);
	vec4 normalEnc = imageLoad(gNormalTex, px);
	vec4 depthPacked = imageLoad(gDepthTex, px);
	float fDepthNorm = UnpackDepth(depthPacked);
	if(fDepthNorm <= 0.0001) return;

	//4 G-buffer targets store specular in GB3; the standard 3 target layout packs it in
	//normal alpha (intensity) and depth alpha (power).
	vec2 specVals;
	if(pc.mlUseExtra != 0)
	{
		vec4 specVal = imageLoad(gSpecTex, px);
		specVals = specVal.xy;
	}
	else
	{
		specVals = vec2(normalEnc.w, depthPacked.w);
	}
	vec3 viewNormal = normalize(normalEnc.rgb * 2.0 - 1.0);
	vec2 ndc = (vec2(px) + 0.5) / vec2(float(gFrame.mlWidth), float(gFrame.mlHeight)) * 2.0 - 1.0;
	float farPlane = gFrame.mfFar;
	float p00 = gFrame.mvProjection[0];
	float p11 = gFrame.mvProjection[5];
	if(abs(p00) < 1e-8 || abs(p11) < 1e-8) return;

	vec3 farPos = vec3(ndc.x * farPlane / p00, ndc.y * farPlane / p11, -farPlane);
	vec3 worldPos = MulPoint(gFrame.mvInvView, farPos * fDepthNorm);
	vec3 worldNormal = normalize(MulDir(gFrame.mvInvView, viewNormal));
	vec3 toCam = gFrame.mvCameraPos.xyz - worldPos;
	float camDist = length(toCam);
	if(camDist < 1e-5) return;
	vec3 viewDir = toCam / camDist;
	vec3 albedo = diff.rgb;

	vec3 sum = vec3(0.0);
	int count = gFrame.mlLightCount;
	for(int i = 0; i < count; ++i)
	{
		Light light = gLights.lights[i];
		//Only lights flagged as handled by the direct shadow pass
		if(light.params.w < 0.5) continue;
		int type = int(light.params.y + 0.5);
		if(type != 0) continue;

		float radius = light.posRadius.w;
		if(radius <= 0.0001) continue;
		vec3 toLight = light.posRadius.xyz - worldPos;
		float d2 = dot(toLight, toLight);
		float r2 = radius * radius;
		if(d2 >= r2) continue;
		float dist = sqrt(d2);
		if(dist < 0.0001) continue;
		vec3 ldir = toLight / dist;
		float ndotl = max(dot(worldNormal, ldir), 0.0);

		float atten = textureLod(gFalloff, clamp(d2 / r2, 0.0, 1.0), 0.0).r;
		if(atten <= 0.0001) continue;

		//Ray traced point light shadow (static + dynamic geometry in the TLAS)
		vec3 shadowOrigin = worldPos + worldNormal * 0.03;
		vec3 toLightB = light.posRadius.xyz - shadowOrigin;
		float shadowDist = length(toLightB);
		if(shadowDist > 0.08)
		{
			rayQueryEXT rq;
			rayQueryInitializeEXT(rq, gTopLevel, gl_RayFlagsOpaqueEXT, 0xFF, shadowOrigin, 0.02, toLightB / shadowDist, shadowDist - 0.05);
			while(rayQueryProceedEXT(rq)) {}
			if(rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) continue;
		}

		vec3 lightColor = light.diffuse.rgb;
		vec3 diffuse = albedo * lightColor * ndotl;
		vec3 specular = vec3(0.0);
		if(light.diffuse.a > 0.0)
		{
			vec3 halfVec = normalize(ldir + viewDir);
			float specPower = exp2(specVals.y * 10.0) + 1.0;
			specular = vec3(light.diffuse.a * specVals.x * pow(clamp(dot(halfVec, worldNormal), 0.0, 1.0), specPower)) * lightColor;
		}
		sum += (diffuse + specular) * atten;
	}

	if(dot(sum, sum) > 1e-12)
	{
		vec4 accum = imageLoad(gAccumTex, px);
		accum.rgb += sum;
		imageStore(gAccumTex, px, accum);
	}
})GLSL";

	//Software BVH fallback: reduced resolution 8-bit shadow mask (bit per handled point light).
	//Push constants params: x dynamic triangle count, y mask scale, z full width, w full height.
	static const char *gpLightingPointShadowMaskSoftware =
	R"GLSL(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
struct Light { vec4 posRadius; vec4 dirHalfAngle; vec4 diffuse; vec4 params; vec4 boxExtents; };
struct Node { float mvMin[3]; int mlLeft; float mvMax[3]; int mlRight; int mlTriangleCount; int mlPad[3]; };
struct Tri { vec4 mvP0; vec4 mvP1; vec4 mvP2; };
layout(std430, set = 0, binding = 0) readonly buffer FrameData {
	float mvView[16]; float mvProjection[16]; float mfNear; float mfFar;
	int mlWidth; int mlHeight; int mlLightCount; int mlPad0; int mlPad1; int mlPad2;
	float mvInvView[16]; vec4 mvCameraPos;
} gFrame;
layout(std430, set = 0, binding = 1) readonly buffer Lights { Light lights[]; } gLights;
layout(std430, set = 0, binding = 2) readonly buffer Nodes { Node nodes[]; } gNodes;
layout(std430, set = 0, binding = 3) readonly buffer Tris { Tri tris[]; } gTris;
layout(std430, set = 0, binding = 4) readonly buffer DynNodes { Node nodes[]; } gDynNodes;
layout(std430, set = 0, binding = 5) readonly buffer DynTris { Tri tris[]; } gDynTris;
layout(set = 0, binding = 6, rgba8) readonly uniform image2D gNormalTex;
layout(set = 0, binding = 7, rgba8) readonly uniform image2D gDepthTex;
layout(r8ui, set = 0, binding = 8) writeonly uniform uimage2D gShadowMask;
layout(push_constant) uniform Push { int mlDynTriCount; int mlMaskScale; int mlWidth; int mlHeight; int mlUseExtra; int mlPad[3]; } pc;
const float kRayTMin = 0.02;

vec3 MulPoint(float m[16], vec3 p)
{
	vec4 v = vec4(p, 1.0);
	return vec3(dot(vec4(m[0], m[1], m[2], m[3]), v),
				dot(vec4(m[4], m[5], m[6], m[7]), v),
				dot(vec4(m[8], m[9], m[10], m[11]), v));
}
vec3 MulDir(float m[16], vec3 d)
{
	vec4 v = vec4(d, 0.0);
	return vec3(dot(vec4(m[0], m[1], m[2], m[3]), v),
				dot(vec4(m[4], m[5], m[6], m[7]), v),
				dot(vec4(m[8], m[9], m[10], m[11]), v));
}
//Any hit test over static and dynamic BVH (early out, no nearest hit needed for shadows)
bool TraceOccluded(vec3 origin, vec3 dir, float tmax)
{
	vec3 invDir;
	invDir.x = abs(dir.x) > 1e-8 ? 1.0 / dir.x : (dir.x >= 0.0 ? 1e12 : -1e12);
	invDir.y = abs(dir.y) > 1e-8 ? 1.0 / dir.y : (dir.y >= 0.0 ? 1e12 : -1e12);
	invDir.z = abs(dir.z) > 1e-8 ? 1.0 / dir.z : (dir.z >= 0.0 ? 1e12 : -1e12);
	for(int pass = 0; pass < 2; ++pass)
	{
		if(pass == 1 && pc.mlDynTriCount <= 0) break;
		int stack[64];
		int sp = 0;
		stack[sp++] = 0;
		while(sp > 0)
		{
			int nodeIdx = stack[--sp];
			Node n = (pass == 0) ? gNodes.nodes[nodeIdx] : gDynNodes.nodes[nodeIdx];
			vec3 vMin = vec3(n.mvMin[0], n.mvMin[1], n.mvMin[2]);
			vec3 vMax = vec3(n.mvMax[0], n.mvMax[1], n.mvMax[2]);
			vec3 t0 = (vMin - origin) * invDir;
			vec3 t1 = (vMax - origin) * invDir;
			vec3 tsmall = min(t0, t1);
			vec3 tbig = max(t0, t1);
			float tNear = max(max(tsmall.x, tsmall.y), max(tsmall.z, kRayTMin));
			float tFar = min(min(tbig.x, tbig.y), min(tbig.z, tmax));
			if(tFar < tNear) continue;
			if(n.mlTriangleCount > 0)
			{
				for(int i = 0; i < n.mlTriangleCount; ++i)
				{
					int ti = n.mlLeft + i;
					Tri tri = (pass == 0) ? gTris.tris[ti] : gDynTris.tris[ti];
					vec3 p0 = tri.mvP0.xyz;
					vec3 p1 = tri.mvP1.xyz;
					vec3 p2 = tri.mvP2.xyz;
					vec3 e1 = p1 - p0;
					vec3 e2 = p2 - p0;
					vec3 pv = cross(dir, e2);
					float det = dot(e1, pv);
					if(abs(det) < 1e-8) continue;
					float invDet = 1.0 / det;
					vec3 tv = origin - p0;
					float u = dot(tv, pv) * invDet;
					if(u < 0.0 || u > 1.0) continue;
					vec3 qv = cross(tv, e1);
					float v = dot(dir, qv) * invDet;
					if(v < 0.0 || u + v > 1.0) continue;
					float t = dot(e2, qv) * invDet;
					if(t > kRayTMin && t < tmax) return true;
				}
			}
			else
			{
				if(sp < 62) { stack[sp++] = n.mlRight; stack[sp++] = n.mlLeft; }
			}
		}
	}
	return false;
}
void main()
{
	ivec2 maskPx = ivec2(gl_GlobalInvocationID.xy);
	int scale = max(1, pc.mlMaskScale);
	ivec2 fullSize = ivec2(pc.mlWidth, pc.mlHeight);
	ivec2 maskSize = ivec2((fullSize.x + scale - 1) / scale, (fullSize.y + scale - 1) / scale);
	if(maskPx.x >= maskSize.x || maskPx.y >= maskSize.y) return;

	uint mask = 0u;
	ivec2 px = clamp(ivec2((vec2(maskPx) + 0.5) * float(scale)), ivec2(0), fullSize - 1);
	vec4 depthPacked = imageLoad(gDepthTex, px);
	float fDepthNorm = dot(depthPacked.rgb, vec3(1.0, 1.0 / 255.0, 1.0 / (255.0 * 255.0)));
	if(fDepthNorm > 0.0001)
	{
		vec4 normalEnc = imageLoad(gNormalTex, px);
		vec3 viewNormal = normalize(normalEnc.rgb * 2.0 - 1.0);
		vec2 ndc = (vec2(px) + 0.5) / vec2(float(fullSize.x), float(fullSize.y)) * 2.0 - 1.0;
		float farPlane = gFrame.mfFar;
		float p00 = gFrame.mvProjection[0];
		float p11 = gFrame.mvProjection[5];
		if(abs(p00) >= 1e-8 && abs(p11) >= 1e-8)
		{
			vec3 farPos = vec3(ndc.x * farPlane / p00, ndc.y * farPlane / p11, -farPlane);
			vec3 worldPos = MulPoint(gFrame.mvInvView, farPos * fDepthNorm);
			vec3 worldNormal = normalize(MulDir(gFrame.mvInvView, viewNormal));
			uint bit = 0u;
			int count = gFrame.mlLightCount;
			for(int i = 0; i < count; ++i)
			{
				Light light = gLights.lights[i];
				if(light.params.w < 0.5) continue;
				int type = int(light.params.y + 0.5);
				if(type != 0) continue;
				uint myBit = bit;
				if(bit < 8u) ++bit;
				float radius = light.posRadius.w;
				if(radius <= 0.0001) continue;
				vec3 toLight = light.posRadius.xyz - worldPos;
				float d2 = dot(toLight, toLight);
				if(d2 >= radius * radius) continue;
				vec3 shadowOrigin = worldPos + worldNormal * 0.03;
				vec3 toL = light.posRadius.xyz - shadowOrigin;
				float dist = length(toL);
				if(myBit < 8u && dist > 0.08)
				{
					if(TraceOccluded(shadowOrigin, toL / dist, dist - 0.05)) mask |= (1u << myBit);
				}
			}
		}
	}
	imageStore(gShadowMask, maskPx, uvec4(mask, 0u, 0u, 0u));
})GLSL";

	//Software fallback direct point shadow shading: same shading as the ray query variant but
	//reads the reduced resolution mask with a 4 tap bilinear filtered visibility.
	static const char *gpLightingDirectPointShadowsSoftware =
	R"GLSL(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
struct Light { vec4 posRadius; vec4 dirHalfAngle; vec4 diffuse; vec4 params; vec4 boxExtents; };
layout(std430, set = 0, binding = 0) readonly buffer FrameData {
	float mvView[16]; float mvProjection[16]; float mfNear; float mfFar;
	int mlWidth; int mlHeight; int mlLightCount; int mlPad0; int mlPad1; int mlPad2;
	float mvInvView[16]; vec4 mvCameraPos;
} gFrame;
layout(std430, set = 0, binding = 1) readonly buffer Lights { Light lights[]; } gLights;
layout(set = 0, binding = 2, rgba8) readonly uniform image2D gDiffuseTex;
layout(set = 0, binding = 3, rgba8) readonly uniform image2D gNormalTex;
layout(set = 0, binding = 4, rgba8) readonly uniform image2D gDepthTex;
layout(set = 0, binding = 5, rgba8) readonly uniform image2D gSpecTex;
layout(set = 0, binding = 6, rgba8) uniform image2D gAccumTex;
layout(set = 0, binding = 7) uniform sampler1D gFalloff;
layout(r8ui, set = 0, binding = 8) readonly uniform uimage2D gShadowMask;
layout(push_constant) uniform Push { int mlDynTriCount; int mlMaskScale; int mlWidth; int mlHeight; int mlUseExtra; int mlPad[3]; } pc;

vec3 MulPoint(float m[16], vec3 p)
{
	vec4 v = vec4(p, 1.0);
	return vec3(dot(vec4(m[0], m[1], m[2], m[3]), v),
				dot(vec4(m[4], m[5], m[6], m[7]), v),
				dot(vec4(m[8], m[9], m[10], m[11]), v));
}
vec3 MulDir(float m[16], vec3 d)
{
	vec4 v = vec4(d, 0.0);
	return vec3(dot(vec4(m[0], m[1], m[2], m[3]), v),
				dot(vec4(m[4], m[5], m[6], m[7]), v),
				dot(vec4(m[8], m[9], m[10], m[11]), v));
}
float UnpackDepth(vec4 packed)
{
	return dot(packed.rgb, vec3(1.0, 1.0 / 255.0, 1.0 / (255.0 * 255.0)));
}
float MaskBit(uint mask, uint bit)
{
	return ((mask >> bit) & 1u) != 0u ? 0.0 : 1.0;
}
void main()
{
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if(px.x >= gFrame.mlWidth || px.y >= gFrame.mlHeight) return;

	vec4 diff = imageLoad(gDiffuseTex, px);
	vec4 normalEnc = imageLoad(gNormalTex, px);
	vec4 depthPacked = imageLoad(gDepthTex, px);
	float fDepthNorm = UnpackDepth(depthPacked);
	if(fDepthNorm <= 0.0001) return;

	//4 G-buffer targets store specular in GB3; the standard 3 target layout packs it in
	//normal alpha (intensity) and depth alpha (power).
	vec2 specVals;
	if(pc.mlUseExtra != 0)
	{
		vec4 specVal = imageLoad(gSpecTex, px);
		specVals = specVal.xy;
	}
	else
	{
		specVals = vec2(normalEnc.w, depthPacked.w);
	}
	vec3 viewNormal = normalize(normalEnc.rgb * 2.0 - 1.0);
	vec2 ndc = (vec2(px) + 0.5) / vec2(float(gFrame.mlWidth), float(gFrame.mlHeight)) * 2.0 - 1.0;
	float farPlane = gFrame.mfFar;
	float p00 = gFrame.mvProjection[0];
	float p11 = gFrame.mvProjection[5];
	if(abs(p00) < 1e-8 || abs(p11) < 1e-8) return;

	vec3 farPos = vec3(ndc.x * farPlane / p00, ndc.y * farPlane / p11, -farPlane);
	vec3 worldPos = MulPoint(gFrame.mvInvView, farPos * fDepthNorm);
	vec3 worldNormal = normalize(MulDir(gFrame.mvInvView, viewNormal));
	vec3 toCam = gFrame.mvCameraPos.xyz - worldPos;
	float camDist = length(toCam);
	if(camDist < 1e-5) return;
	vec3 viewDir = toCam / camDist;
	vec3 albedo = diff.rgb;

	int scale = max(1, pc.mlMaskScale);
	ivec2 fullSize = ivec2(pc.mlWidth, pc.mlHeight);
	ivec2 maskSize = ivec2((fullSize.x + scale - 1) / scale, (fullSize.y + scale - 1) / scale);
	vec2 mf = (vec2(px) + 0.5) / float(scale) - 0.5;
	ivec2 mbase = ivec2(floor(mf));
	vec2 mfrac = mf - vec2(mbase);
	ivec2 mc00 = clamp(mbase, ivec2(0), maskSize - 1);
	ivec2 mc10 = clamp(mbase + ivec2(1, 0), ivec2(0), maskSize - 1);
	ivec2 mc01 = clamp(mbase + ivec2(0, 1), ivec2(0), maskSize - 1);
	ivec2 mc11 = clamp(mbase + ivec2(1, 1), ivec2(0), maskSize - 1);
	float w00 = (1.0 - mfrac.x) * (1.0 - mfrac.y);
	float w10 = mfrac.x * (1.0 - mfrac.y);
	float w01 = (1.0 - mfrac.x) * mfrac.y;
	float w11 = mfrac.x * mfrac.y;

	vec3 sum = vec3(0.0);
	uint bit = 0u;
	int count = gFrame.mlLightCount;
	for(int i = 0; i < count; ++i)
	{
		Light light = gLights.lights[i];
		if(light.params.w < 0.5) continue;
		int type = int(light.params.y + 0.5);
		if(type != 0) continue;
		uint myBit = bit;
		if(bit < 8u) ++bit;

		float radius = light.posRadius.w;
		if(radius <= 0.0001) continue;
		vec3 toLight = light.posRadius.xyz - worldPos;
		float d2 = dot(toLight, toLight);
		float r2 = radius * radius;
		if(d2 >= r2) continue;
		float dist = sqrt(d2);
		if(dist < 0.0001) continue;
		vec3 ldir = toLight / dist;
		float ndotl = max(dot(worldNormal, ldir), 0.0);

		float atten = textureLod(gFalloff, clamp(d2 / r2, 0.0, 1.0), 0.0).r;
		if(atten <= 0.0001) continue;

		float visibility = 1.0;
		if(myBit < 8u)
		{
			visibility = w00 * MaskBit(imageLoad(gShadowMask, mc00).r, myBit) +
						 w10 * MaskBit(imageLoad(gShadowMask, mc10).r, myBit) +
						 w01 * MaskBit(imageLoad(gShadowMask, mc01).r, myBit) +
						 w11 * MaskBit(imageLoad(gShadowMask, mc11).r, myBit);
			if(visibility <= 0.001) continue;
		}

		vec3 lightColor = light.diffuse.rgb;
		vec3 diffuse = albedo * lightColor * ndotl;
		vec3 specular = vec3(0.0);
		if(light.diffuse.a > 0.0)
		{
			vec3 halfVec = normalize(ldir + viewDir);
			float specPower = exp2(specVals.y * 10.0) + 1.0;
			specular = vec3(light.diffuse.a * specVals.x * pow(clamp(dot(halfVec, worldNormal), 0.0, 1.0), specPower)) * lightColor;
		}
		sum += (diffuse + specular) * (atten * visibility);
	}

	if(dot(sum, sum) > 1e-12)
	{
		vec4 accum = imageLoad(gAccumTex, px);
		accum.rgb += sum;
		imageStore(gAccumTex, px, accum);
	}
})GLSL";

}
#endif // HPL_VULKAN_LIGHTING_SHADERS_H
