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

/*
 * The shaders in this file, except the temporal ones, are based on CMAA2.hlsl, Conservative Morphological Anti-Aliasing version 2.3
 * by Filip Strugar, https://github.com/GameTechDev/CMAA2
 *
 * Copyright (c) 2018, Intel Corporation
 *
 * Licensed under the Apache License, Version 2.0 ( the "License" );
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License. It is in LICENSE-Apache-2.0.txt in this folder.
 *
 * Changes from the original: written in GLSL and in the style of this engine, without multisampling and the
 * options that are not used, works on colors made for the screen, no edges at the border of the screen,
 * and full lists are checked in the shaders.
 */

#include "impl/vulkan/VulkanAntiAliasing.h"

#include "impl/vulkan/LowLevelGraphicsVulkan.h"
#include "impl/vulkan/VulkanTexture.h"

#include "math/Math.h"
#include "system/LowLevelSystem.h"

#include <string.h>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// SHADERS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static const char *gpAntiAliasingCommon =
R"GLSL(#version 450

layout(binding = 0, rgba16f) uniform image2D gColorMap;
layout(binding = 1, r8ui) uniform uimage2D gEdgeMap;			//Two pixels in each, 4 bits per pixel
layout(binding = 2, r32ui) uniform uimage2D gFirstItemMap;		//Newest item in each 2x2 pixels

layout(std430, binding = 3) buffer cCounters
{
	uvec4 vGroupNum;		//For the indirect dispatch
	uint lShapeNum;
	uint lQuadNum;
	uint lItemNum;
	uint lCurrentNum;		//How many the pass that runs now has to do
} gCounters;

layout(std430, binding = 4) buffer cShapes{ uint gvShapes[]; };	//Pixels with a corner
layout(std430, binding = 5) buffer cQuads{ uint gvQuads[]; };		//2x2 pixels with items
layout(std430, binding = 6) buffer cItems{ uvec2 gvItems[]; };		//x next item, y color

layout(push_constant) uniform cFrame
{
	ivec4 vSize;	//xy size, z the pass to get the number of groups for, w if the temporal part comes after this
} gFrame;

const uint kNoItem = 0xFFFFFFFF;
const uint kShapeGroupSize = 128;
const uint kQuadGroupSize = 32;

//The colors in the game are made for the screen, but must be linear when they are mixed
vec3 LoadColor(ivec2 avPixel)
{
	vec3 vColor = imageLoad(gColorMap, clamp(avPixel, ivec2(0), gFrame.vSize.xy - 1)).rgb;
	return vColor * vColor;
}

//Edges of a pixel: 1 right, 2 below, 4 left, 8 above
uint LoadEdges(ivec2 avPixel)
{
	if(any(lessThan(avPixel, ivec2(0))) || any(greaterThanEqual(avPixel, gFrame.vSize.xy))) return 0;
	return (imageLoad(gEdgeMap, ivec2(avPixel.x >> 1, avPixel.y)).x >> ((avPixel.x & 1) * 4)) & 0xF;
}

vec4 LoadEdgesFloat(ivec2 avPixel)
{
	uint lEdges = LoadEdges(avPixel);
	return vec4(notEqual(uvec4(lEdges) & uvec4(1, 2, 4, 8), uvec4(0)));
}

//11 bits red and green, 10 blue, with a 4 bit exponent
uint PackColor(vec3 avColor)
{
	avColor = clamp(avColor, vec3(0.0), vec3(1.0));
	uvec3 vHalf = uvec3(packHalf2x16(vec2(avColor.r, 0)), packHalf2x16(vec2(avColor.g, 0)), packHalf2x16(vec2(avColor.b, 0)));
	return (((vHalf.r + 4) >> 3) & 0x000007FF) | (((vHalf.g + 4) << 8) & 0x003FF800) | (((vHalf.b + 8) << 18) & 0xFFC00000);
}

vec3 UnpackColor(uint alColor)
{
	return vec3(unpackHalf2x16((alColor << 3) & 0x3FF8).x, unpackHalf2x16((alColor >> 8) & 0x3FF8).x, unpackHalf2x16((alColor >> 18) & 0x3FF0).x);
}
)GLSL";

	//-----------------------------------------------------------------------

	//Finds the edges, and the pixels that have a corner. Each group does 14x14 blocks of 2x2 pixels, the ones around them
	//are only there to be read.
	static const char *gpAntiAliasingEdgePass =
R"GLSL(
layout(local_size_x = 16, local_size_y = 16) in;

const int kGroupSize = 16;
const float kEdgeThreshold = 0.05;
const float kLocalContrast = 0.10;	//An edge next to much stronger ones is not seen

shared vec4 gvEdgesX[kGroupSize * kGroupSize];	//Difference to the pixel on the right
shared vec4 gvEdgesY[kGroupSize * kGroupSize];	//and to the one below

vec2 vNear[4][4];

float GetContrastX(int alX, int alY)
{
	return max(max(vNear[alX][alY-1].y, vNear[alX][alY].y), max(vNear[alX+1][alY-1].y, vNear[alX+1][alY].y)) * kLocalContrast;
}

float GetContrastY(int alX, int alY)
{
	return max(max(vNear[alX-1][alY].x, vNear[alX][alY].x), max(vNear[alX-1][alY+1].x, vNear[alX][alY+1].x)) * kLocalContrast;
}

uint IsEdgeX(int alX, int alY){ return vNear[alX][alY].x - GetContrastX(alX, alY) > kEdgeThreshold ? 1 : 0; }
uint IsEdgeY(int alX, int alY){ return vNear[alX][alY].y - GetContrastY(alX, alY) > kEdgeThreshold ? 1 : 0; }

void LoadQuad(int alIdx, out vec2 av00, out vec2 av10, out vec2 av01, out vec2 av11)
{
	vec4 vX = gvEdgesX[alIdx];
	vec4 vY = gvEdgesY[alIdx];
	av00 = vec2(vX.x, vY.x);
	av10 = vec2(vX.y, vY.y);
	av01 = vec2(vX.z, vY.z);
	av11 = vec2(vX.w, vY.w);
}

void main()
{
	ivec2 vLocal = ivec2(gl_LocalInvocationID.xy);
	ivec2 vPixel = (ivec2(gl_WorkGroupID.xy) * (kGroupSize - 2) + vLocal - 1) * 2;
	int lIdx = vLocal.x + vLocal.y * kGroupSize;

	//////////////////////////
	//How different pixels next to each other are
	float vLuma[8];
	for(int i=0; i<8; ++i)
	{
		ivec2 vPos = clamp(vPixel + ivec2(i % 3, i / 3), ivec2(0), gFrame.vSize.xy - 1);
		vLuma[i] = dot(imageLoad(gColorMap, vPos).rgb, vec3(0.299, 0.587, 0.114));
	}
	vec4 vEdgesX = abs(vec4(vLuma[0], vLuma[1], vLuma[3], vLuma[4]) - vec4(vLuma[1], vLuma[2], vLuma[4], vLuma[5]));
	vec4 vEdgesY = abs(vec4(vLuma[0], vLuma[1], vLuma[3], vLuma[4]) - vec4(vLuma[3], vLuma[4], vLuma[6], vLuma[7]));
	gvEdgesX[lIdx] = vEdgesX;
	gvEdgesY[lIdx] = vEdgesY;

	memoryBarrierShared();
	barrier();

	if(any(equal(vLocal, ivec2(0))) || any(equal(vLocal, ivec2(kGroupSize - 1))) || any(greaterThanEqual(vPixel, gFrame.vSize.xy))) return;

	//////////////////////////
	//Skip if there is nothing here
	vec2 vAbove = gvEdgesY[lIdx - kGroupSize].zw;
	vec2 vLeft = gvEdgesX[lIdx - 1].yw;
	uvec4 vEdges = uvec4(0);
	if(any(greaterThan(max(max(vEdgesX, vEdgesY), vec4(vAbove, vLeft)), vec4(0.0))))
	{
		imageStore(gFirstItemMap, vPixel / 2, uvec4(kNoItem));

		//////////////////////////
		//The 2x2 pixels are in the middle
		vec2 vNone0, vNone1, vNone2;
		LoadQuad(lIdx - kGroupSize - 1,	vNone0, vNone1, vNone2, vNear[0][0]);
		LoadQuad(lIdx - kGroupSize,		vNone0, vNone1, vNear[1][0], vNear[2][0]);
		LoadQuad(lIdx - kGroupSize + 1,	vNone0, vNone1, vNear[3][0], vNone2);
		LoadQuad(lIdx - 1,				vNone0, vNear[0][1], vNone1, vNear[0][2]);
		LoadQuad(lIdx,					vNear[1][1], vNear[2][1], vNear[1][2], vNear[2][2]);
		LoadQuad(lIdx + 1,				vNear[3][1], vNone0, vNear[3][2], vNone1);
		LoadQuad(lIdx + kGroupSize - 1,	vNone0, vNear[0][3], vNone1, vNone2);
		LoadQuad(lIdx + kGroupSize,		vNear[1][3], vNear[2][3], vNone0, vNone1);

		uvec4 vRight = uvec4(IsEdgeX(1,1), IsEdgeX(2,1), IsEdgeX(1,2), IsEdgeX(2,2));
		uvec4 vBelow = uvec4(IsEdgeY(1,1), IsEdgeY(2,1), IsEdgeY(1,2), IsEdgeY(2,2));
		uvec4 vOnLeft = uvec4(IsEdgeX(0,1), vRight.x, IsEdgeX(0,2), vRight.z);
		uvec4 vOnTop = uvec4(IsEdgeY(1,0), IsEdgeY(2,0), vBelow.x, vBelow.y);
		vEdges = vRight | (vBelow << 1) | (vOnLeft << 2) | (vOnTop << 3);

		//////////////////////////
		//Corners are looked at in the next pass
		uvec4 vCorner = (vRight | vOnLeft) & (vBelow | vOnTop);
		for(int i=0; i<4; ++i)
		{
			ivec2 vPos = vPixel + ivec2(i & 1, i >> 1);
			if(vCorner[i]==0 || any(greaterThanEqual(vPos, gFrame.vSize.xy))) continue;

			uint lShape = atomicAdd(gCounters.lShapeNum, 1);
			if(lShape < gvShapes.length()) gvShapes[lShape] = (uint(vPos.x) << 16) | uint(vPos.y);
		}
	}

	//Must also be written if empty, since it still has the edges of the last frame
	imageStore(gEdgeMap, ivec2(vPixel.x / 2, vPixel.y), uvec4(vEdges.x | (vEdges.y << 4)));
	imageStore(gEdgeMap, ivec2(vPixel.x / 2, vPixel.y + 1), uvec4(vEdges.z | (vEdges.w << 4)));
}
)GLSL";

	//-----------------------------------------------------------------------

	//How many groups the next pass needs
	static const char *gpAntiAliasingGroupNumPass =
R"GLSL(
layout(local_size_x = 1) in;

void main()
{
	if(gFrame.vSize.z == 0)
	{
		gCounters.lCurrentNum = min(gCounters.lShapeNum, uint(gvShapes.length()));
		gCounters.vGroupNum = uvec4((gCounters.lCurrentNum + kShapeGroupSize - 1) / kShapeGroupSize, 1, 1, 0);
	}
	else
	{
		gCounters.lCurrentNum = min(gCounters.lQuadNum, uint(gvQuads.length()));
		gCounters.vGroupNum = uvec4(1, (gCounters.lCurrentNum + kQuadGroupSize - 1) / kQuadGroupSize, 1, 0);

		//For the next frame
		gCounters.lShapeNum = 0;
		gCounters.lQuadNum = 0;
		gCounters.lItemNum = 0;
	}
}
)GLSL";

	//-----------------------------------------------------------------------

	//Looks at the shape of the edges around each corner. A small shape blurs the pixel a little, a step in a long line
	//is smoothed along the whole line.
	static const char *gpAntiAliasingShapePass =
R"GLSL(
layout(local_size_x = 128) in;	//Same as kShapeGroupSize

const int kMaxLineLength = 86;
const float kSimpleBlur = 0.10;
const float kSymmetryOffset = 0.22;
const float kDampening = 0.15;
const uint kMaxLineItems = 768;
const uint kEmptyLineItem = 0xFFFFFFFF;

//Lines are split to pixels that the whole group works on
shared uint glLineItemNum;
shared uvec2 gvLineItems[kMaxLineItems];

void StoreItem(ivec2 avPixel, vec3 avColor, bool abLine)
{
	uint lItem = atomicAdd(gCounters.lItemNum, 1);
	if(lItem >= gvItems.length()) return;

	//2 bits place in the 2x2 pixels, 1 bit if part of a line and the rest is the index
	uint lHeader = (uint((avPixel.y & 1) * 2 + (avPixel.x & 1)) << 30) | (abLine ? 1u << 26 : 0);
	ivec2 vQuad = avPixel / 2;
	uint lNext = imageAtomicExchange(gFirstItemMap, vQuad, lItem | lHeader);
	gvItems[lItem] = uvec2(lNext, PackColor(avColor));

	if(lNext == kNoItem)
	{
		uint lQuad = atomicAdd(gCounters.lQuadNum, 1);
		if(lQuad < gvQuads.length()) gvQuads[lQuad] = (uint(vQuad.x) << 16) | uint(vQuad.y);
	}
}

//Edges are right, below, left and above
vec4 GetSimpleBlend(vec4 avEdges, vec4 avLeft, vec4 avRight, vec4 avAbove, vec4 avBelow)
{
	vec4 vBlend = avEdges;
	float fBlur = kSimpleBlur;

	//Corner with two edges
	if(dot(avEdges, vec4(1.0)) == 2.0)
	{
		fBlur *= 0.75;
		vBlend.r += 0.9 * (avEdges.g * avAbove.r * (1.0 - avLeft.g) +	avEdges.a * avBelow.r * (1.0 - avLeft.a));
		vBlend.g += 0.9 * (avEdges.b * avRight.g * (1.0 - avAbove.b) +	avEdges.r * avLeft.g * (1.0 - avAbove.r));
		vBlend.b += 0.9 * (avEdges.a * avBelow.b * (1.0 - avRight.a) +	avEdges.g * avAbove.b * (1.0 - avRight.g));
		vBlend.a += 0.9 * (avEdges.r * avLeft.a * (1.0 - avBelow.r) +	avEdges.b * avRight.a * (1.0 - avBelow.b));
	}

	//Less blur where there are many edges, keeps text and details of textures
	float fEdgesAround = dot(avLeft.bga + avRight.rga + avAbove.rba + avBelow.rgb, vec3(1.0));
	return vBlend * fBlur * clamp(1.30 - fEdgesAround / 10.0, 0.0, 1.0);
}

//x normal step, y inverted step
vec2 GetStepScore(vec4 avEdges, vec4 avLeft, vec4 avRight, vec4 avRight2)
{
	float fNormal = avEdges.r * avEdges.a * avRight.g;
	fNormal *= 2.0 + (avLeft.a + avRight2.g) - (avEdges.g + avRight.a) - 0.7 * (avRight2.a + avLeft.g + avEdges.b + avRight.r);
	float fInverted = avEdges.r * avEdges.g * avRight.a;
	fInverted *= 2.0 + (avLeft.g + avRight2.a) - (avEdges.a + avRight.g) - 0.7 * (avRight2.g + avLeft.a + avEdges.b + avRight.r);
	return vec2(fNormal, fInverted);
}

//How far the line goes on both sides of the step
ivec2 GetLineLengths(ivec2 avPixel, bool abHorizontal, bool abInverted, ivec2 avRight)
{
	uint lMaskLeft = abHorizontal ? 8 : 4;
	uint lMaskRight = abHorizontal ? 2 : 1;
	if(abInverted)
	{
		uint lTemp = lMaskLeft;
		lMaskLeft = lMaskRight;
		lMaskRight = lTemp;
	}

	ivec2 vLength = ivec2(1);
	bool bLeft = true, bRight = true;
	while(bLeft || bRight)
	{
		bLeft = bLeft && (LoadEdges(avPixel - avRight * vLength.x) & lMaskLeft) != 0;
		bRight = bRight && (LoadEdges(avPixel + avRight * (vLength.y + 1)) & lMaskRight) != 0;
		vLength += ivec2(bLeft, bRight);

		//No need to go on if one side is already a lot longer than the other
		float fMax = float(max(vLength.x, vLength.y));
		if(fMax >= min(float(kMaxLineLength), 1.25 * float(min(vLength.x, vLength.y)) - 0.25)) break;
	}
	return vLength;
}

void StoreLinePixel(ivec2 avPixel, bool abHorizontal, bool abInverted, int alOffset, float afAmount)
{
	ivec2 vPixel = avPixel + (abHorizontal ? ivec2(1, 0) : ivec2(0, -1)) * alOffset;
	ivec2 vSide = abHorizontal ? ivec2(0, -1) : ivec2(-1, 0);
	if(abInverted != (alOffset > 0)) vSide = -vSide;

	StoreItem(vPixel, mix(LoadColor(vPixel), LoadColor(vPixel + vSide), afAmount), true);
}

void BlendLine(ivec2 avPixel, bool abHorizontal, bool abInverted, float afScore, vec2 avLength)
{
	vec2 vOdd = kSymmetryOffset * (avLength - 2.0 * trunc(avLength / 2.0));
	float fDampen = clamp((avLength.x + avLength.y - afScore) * kDampening, 0.0, 1.0);

	int lFrom = 1 - int(floor((avLength.x + 1.0) / 2.0));
	int lTo = int(floor((avLength.y + 1.0) / 2.0));
	uint lNum = uint(lTo - lFrom + 1);

	float fStep = 1.0 / (float(lNum) - vOdd.x - vOdd.y);
	float fStart = (0.5 - vOdd.x - float(lFrom)) * fStep;

	//If there are too many for the group then do them here. What is left of the list must be skipped.
	uint lFirst = atomicAdd(glLineItemNum, lNum);
	bool bShared = lFirst + lNum <= kMaxLineItems;
	if(bShared==false)
	{
		for(uint i=lFirst; i<kMaxLineItems; ++i) gvLineItems[i] = uvec2(kEmptyLineItem);
	}

	for(int i=lFrom; i<=lTo; ++i)
	{
		float fAmount = fStep * float(i) + fStart;
		if(i > 0) fAmount = 1.0 - fAmount;
		fAmount = clamp(fAmount * fDampen, 0.0, 1.0);

		if(bShared)
		{
			gvLineItems[lFirst + uint(i - lFrom)] = uvec2(	(uint(avPixel.x) << 16) | uint(avPixel.y),
															(abHorizontal ? 1u << 31 : 0) | (abInverted ? 1u << 30 : 0) | (uint(i + 256) << 16) | uint(fAmount * 65535.0 + 0.5));
		}
		else StoreLinePixel(avPixel, abHorizontal, abInverted, i, fAmount);
	}
}

void DoShape(ivec2 avPixel)
{
	vec4 vEdges = LoadEdgesFloat(avPixel);
	vec4 vLeft = LoadEdgesFloat(avPixel + ivec2(-1, 0));
	vec4 vRight = LoadEdgesFloat(avPixel + ivec2(1, 0));
	vec4 vAbove = LoadEdgesFloat(avPixel + ivec2(0, -1));
	vec4 vBelow = LoadEdgesFloat(avPixel + ivec2(0, 1));

	//////////////////////////
	//Small shape
	vec4 vBlend = GetSimpleBlend(vEdges, vLeft, vRight, vAbove, vBelow);
	vec3 vColor = LoadColor(avPixel) * (1.0 - dot(vBlend, vec4(1.0)));
	if(vBlend.r > 0.0) vColor += vBlend.r * LoadColor(avPixel + ivec2(1, 0));
	if(vBlend.g > 0.0) vColor += vBlend.g * LoadColor(avPixel + ivec2(0, 1));
	if(vBlend.b > 0.0) vColor += vBlend.b * LoadColor(avPixel + ivec2(-1, 0));
	if(vBlend.a > 0.0) vColor += vBlend.a * LoadColor(avPixel + ivec2(0, -1));
	StoreItem(avPixel, vColor, false);

	//////////////////////////
	//Step in a line. For vertical ones everything is turned 90 degrees.
	vec2 vScore = GetStepScore(vEdges, vLeft, vRight, LoadEdgesFloat(avPixel + ivec2(2, 0)));
	vec2 vScoreVertical = GetStepScore(vEdges.argb, vBelow.argb, vAbove.argb, LoadEdgesFloat(avPixel + ivec2(0, -2)).argb);

	bool bHorizontal = max(vScoreVertical.x, vScoreVertical.y) <= max(max(vScore.x, vScore.y), 0.0);
	if(bHorizontal==false) vScore = vScoreVertical;
	float fScore = max(vScore.x, vScore.y);
	if(fScore <= 0.0) return;

	bool bInverted = vScore.y > vScore.x;
	fScore = floor(clamp(4.0 - fScore, 0.0, 3.0));	//0 is best
	vec2 vLength = vec2(GetLineLengths(avPixel, bHorizontal, bInverted, bHorizontal ? ivec2(1, 0) : ivec2(0, -1))) - fScore;
	if(vLength.x + vLength.y >= 5.0) BlendLine(avPixel, bHorizontal, bInverted, fScore, vLength);
}

void main()
{
	if(gl_LocalInvocationID.x == 0) glLineItemNum = 0;
	memoryBarrierShared();
	barrier();

	if(gl_GlobalInvocationID.x < gCounters.lCurrentNum)
	{
		uint lShape = gvShapes[gl_GlobalInvocationID.x];
		DoShape(ivec2(lShape >> 16, lShape & 0xFFFF));
	}

	memoryBarrierShared();
	barrier();

	uint lNum = min(glLineItemNum, kMaxLineItems);
	for(uint i=gl_LocalInvocationID.x; i<lNum; i += kShapeGroupSize)
	{
		uvec2 vItem = gvLineItems[i];
		if(vItem.x == kEmptyLineItem) continue;

		StoreLinePixel(	ivec2(vItem.x >> 16, vItem.x & 0xFFFF), (vItem.y >> 31) != 0, ((vItem.y >> 30) & 1) != 0,
						int((vItem.y >> 16) & 0x3FFF) - 256, float(vItem.y & 0xFFFF) / 65535.0);
	}
}
)GLSL";

	//-----------------------------------------------------------------------

	//The color of a pixel is the average of all its items
	static const char *gpAntiAliasingApplyPass =
R"GLSL(
layout(local_size_x = 4, local_size_y = 32) in;	//One for each of the 2x2 pixels, and kQuadGroupSize

void main()
{
	if(gl_GlobalInvocationID.y >= gCounters.lCurrentNum) return;

	uint lQuad = gvQuads[gl_GlobalInvocationID.y];
	ivec2 vQuad = ivec2(lQuad >> 16, lQuad & 0xFFFF);
	uint lPlace = gl_LocalInvocationID.x;

	uint lItem = imageLoad(gFirstItemMap, vQuad).x;
	vec4 vSum = vec4(0.0);
	bool bLine = false;
	for(int i=0; i<32 && lItem != kNoItem; ++i)
	{
		uvec2 vItem = gvItems[lItem & ((1u << 26) - 1)];
		if((lItem >> 30) == lPlace)
		{
			float fWeight = 0.8;
			if((lItem & (1u << 26)) != 0)
			{
				fWeight = 1.8;
				bLine = true;
			}
			vSum += vec4(UnpackColor(vItem.y), 1.0) * fWeight;
		}
		lItem = vItem.x;
	}
	if(vSum.a == 0.0) return;

	//The alpha tells the temporal part where there is a line, it sets it back after that
	imageStore(gColorMap, vQuad * 2 + ivec2(lPlace & 1, lPlace >> 1), vec4(sqrt(vSum.rgb / vSum.a), bLine && gFrame.vSize.w != 0 ? 0.0 : 1.0));
}
)GLSL";

	//-----------------------------------------------------------------------

	//The temporal part is not from CMAA2. It keeps edges steady when the camera moves, by mixing them with the last frame.
	static const char *gpAntiAliasingTemporalCommon =
R"GLSL(#version 450
layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 0, rgba16f) uniform image2D gColorMap;
layout(binding = 1, rgba8) readonly uniform image2D gDepthMap;
layout(binding = 2) uniform sampler2D gHistoryMap;					//rgb color, a distance in meters
layout(binding = 3, rgba16f) uniform image2D gNewHistoryMap;

layout(push_constant) uniform cFrame
{
	vec4 vToHistory[3];		//From the view now to the view in the last frame
	vec4 vFarPlane;			//xy half size, z distance
	vec4 vHistoryScale;		//xy projection in the last frame, zw size of a pixel in the history
	ivec4 vSize;			//xy size, z if there is a last frame
} gFrame;
)GLSL";

	//-----------------------------------------------------------------------

	static const char *gpAntiAliasingTemporalPass =
R"GLSL(
const float kHistoryAmount = 0.8;
const float kHistoryAmountFast = 0.5;	//When it moves this many pixels or more it is only blurred by more
const float kFastSpeed = 24.0;
const float kLineAmount = 0.2;			//Lines are already smooth and as steady as they can be, more would only blur them
const vec2 kContrast = vec2(0.02, 0.08);	//Nothing to steady below x
const float kMaxDistanceDiff = 0.04;
const float kHistorySharpness = 0.7;		//0.5 is Catmull-Rom

float GetLuma(vec3 avColor){ return dot(avColor, vec3(0.299, 0.587, 0.114)); }

//0-1 where 1 is the far plane, which also is used if nothing has been drawn
float GetDepth(ivec2 avPixel)
{
	float fDepth = dot(imageLoad(gDepthMap, clamp(avPixel, ivec2(0), gFrame.vSize.xy - 1)).rgb, vec3(1.0, 1.0 / 255.0, 1.0 / 65025.0));
	return fDepth > 0.0 ? fDepth : 1.0;
}

//Bicubic filter, stays sharp when the history is moved over and over
vec3 LoadHistory(vec2 avPixel)
{
	vec2 vCenter = floor(avPixel - 0.5) + 0.5;
	vec2 f = avPixel - vCenter;
	const float a = kHistorySharpness;
	vec2 w0 = -a * f * (1.0 - f) * (1.0 - f);
	vec2 w1 = 1.0 + f * f * ((2.0 - a) * f - (3.0 - a));
	vec2 w3 = -a * f * f * (1.0 - f);
	vec2 w2 = 1.0 - w0 - w1 - w3;
	vec2 w12 = w1 + w2;

	vec2 vMul = gFrame.vHistoryScale.zw;
	vec2 vMin = 0.5 * vMul, vMax = (vec2(gFrame.vSize.xy) - 0.5) * vMul;
	vec2 v0 = clamp((vCenter - 1.0) * vMul, vMin, vMax);
	vec2 v12 = clamp((vCenter + w2 / w12) * vMul, vMin, vMax);
	vec2 v3 = clamp((vCenter + 2.0) * vMul, vMin, vMax);

	//The corners matter so little that they are left out
	vec4 vSum = vec4(textureLod(gHistoryMap, v12, 0.0).rgb, 1.0) * (w12.x * w12.y);
	vSum += vec4(textureLod(gHistoryMap, vec2(v12.x, v0.y), 0.0).rgb, 1.0) * (w12.x * w0.y);
	vSum += vec4(textureLod(gHistoryMap, vec2(v12.x, v3.y), 0.0).rgb, 1.0) * (w12.x * w3.y);
	vSum += vec4(textureLod(gHistoryMap, vec2(v0.x, v12.y), 0.0).rgb, 1.0) * (w0.x * w12.y);
	vSum += vec4(textureLod(gHistoryMap, vec2(v3.x, v12.y), 0.0).rgb, 1.0) * (w3.x * w12.y);
	return vSum.rgb / vSum.a;
}

void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vSize.xy))) return;

	//////////////////////////
	//What is around the pixel. At an edge the pixel moves like what is closest.
	vec4 vColorLine = imageLoad(gColorMap, vPixel);
	vec3 vColor = vColorLine.rgb;
	vec3 vMin = vColor, vMax = vColor;
	float fNoLine = vColorLine.a;
	for(int i=0; i<9; ++i)
	{
		if(i == 4) continue;
		vec4 vNear = imageLoad(gColorMap, clamp(vPixel + ivec2(i % 3, i / 3) - 1, ivec2(0), gFrame.vSize.xy - 1));
		vMin = min(vMin, vNear.rgb);
		vMax = max(vMax, vNear.rgb);
		fNoLine = min(fNoLine, vNear.a);
	}

	float fDepth = GetDepth(vPixel);
	ivec2 vClosest = vPixel;
	for(int i=0; i<4; ++i)
	{
		ivec2 vPos = vPixel + ivec2((i & 1) * 2 - 1, (i & 2) - 1);
		float fNearDepth = GetDepth(vPos);
		if(fNearDepth < fDepth){ fDepth = fNearDepth; vClosest = vPos; }
	}
	vec4 vNewHistory = vec4(vColor, fDepth * gFrame.vFarPlane.z);

	//////////////////////////
	//Where it was in the last frame
	float fAmount = smoothstep(kContrast.x, kContrast.y, GetLuma(vMax - vMin));
	if(gFrame.vSize.z != 0 && fAmount > 0.0)
	{
		vec2 vScreenPos = (vec2(vClosest) + 0.5) / vec2(gFrame.vSize.xy) * 2.0 - 1.0;
		vec4 vPos = vec4(vec3(vScreenPos * gFrame.vFarPlane.xy, -gFrame.vFarPlane.z) * fDepth, 1.0);
		vec3 vOldPos = vec3(dot(gFrame.vToHistory[0], vPos), dot(gFrame.vToHistory[1], vPos), dot(gFrame.vToHistory[2], vPos));
		float fDistance = max(-vOldPos.z, 0.001);
		vec2 vMove = ((vOldPos.xy * gFrame.vHistoryScale.xy / fDistance) * 0.5 + 0.5) * vec2(gFrame.vSize.xy) - (vec2(vClosest) + 0.5);
		vec2 vOldPixel = vec2(vPixel) + 0.5 + vMove;

		if(all(greaterThan(vOldPixel, vec2(0.5))) && all(lessThan(vOldPixel, vec2(gFrame.vSize.xy) - 0.5)))
		{
			//Something else was there if the distance is wrong. Either it has moved, or it was behind something.
			vec4 vDiff = abs(textureGather(gHistoryMap, vOldPixel * gFrame.vHistoryScale.zw, 3) / fDistance - 1.0);
			if(min(min(vDiff.x, vDiff.y), min(vDiff.z, vDiff.w)) < kMaxDistanceDiff)
			{
				fAmount *= mix(kHistoryAmount, kHistoryAmountFast, min(length(vMove) / kFastSpeed, 1.0)) * (fNoLine == 0.0 ? kLineAmount : 1.0);

				//Colors that are not here now can not be used. Mixed as light.
				vec3 vHistory = clamp(LoadHistory(vOldPixel), vMin, vMax);
				vNewHistory.rgb = sqrt(mix(vColor * vColor, vHistory * vHistory, fAmount));
			}
		}
	}

	imageStore(gNewHistoryMap, vPixel, vNewHistory);
}
)GLSL";

	//-----------------------------------------------------------------------

	static const char *gpAntiAliasingTemporalCopyPass =
R"GLSL(
void main()
{
	ivec2 vPixel = ivec2(gl_GlobalInvocationID.xy);
	if(any(greaterThanEqual(vPixel, gFrame.vSize.xy))) return;
	imageStore(gColorMap, vPixel, vec4(imageLoad(gNewHistoryMap, vPixel).rgb, 1.0));
}
)GLSL";

	//-----------------------------------------------------------------------

	enum eAntiAliasingTemporalBinding
	{
		eAntiAliasingTemporalBinding_Color,
		eAntiAliasingTemporalBinding_Depth,
		eAntiAliasingTemporalBinding_History,
		eAntiAliasingTemporalBinding_NewHistory,
		eAntiAliasingTemporalBinding_LastEnum
	};

	/**
	 * Same layout as cFrame in the temporal shaders
	 */
	class cAntiAliasingTemporalGpuFrame
	{
	public:
		float mvToHistory[12];
		float mvFarPlane[4];
		float mvHistoryScale[4];
		int mvSize[4];
	};

	//-----------------------------------------------------------------------

	enum eAntiAliasingBinding
	{
		eAntiAliasingBinding_Color,
		eAntiAliasingBinding_Edges,
		eAntiAliasingBinding_FirstItem,
		eAntiAliasingBinding_Counters,
		eAntiAliasingBinding_Lists,		//Shapes, quads and items
		eAntiAliasingBinding_LastEnum = eAntiAliasingBinding_Lists + 3
	};

	/**
	 * Same layout as cFrame in the shader
	 */
	class cAntiAliasingGpuFrame
	{
	public:
		int mvSize[4];
	};

	static const int glCountersSize = 32;	//Same as cCounters in the shader
	static const int glQuadsPerGroup = 14;

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanAntiAliasing::cVulkanAntiAliasing()
	{
		mpGfx = NULL;
		mpDevice = NULL;
		mbFormatWarned = false;
		mbNoMemory = false;
		mHistorySampler = VK_NULL_HANDLE;
		mvHistorySize = cVector2l(0,0);
		mlHistoryIdx = 0;
		mbHistoryUsed = false;
		mlHistoryFrame = 0;
		mbTemporalActive = true;
		mvBufferSize = cVector2l(0,0);
		mBuffer = VK_NULL_HANDLE;
		mpBufferAlloc = NULL;
		for(int i=0; i<3; ++i) mvListOffset[i] = mvListSize[i] = 0;
	}

	cVulkanAntiAliasing::~cVulkanAntiAliasing()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanAntiAliasing::Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice)
	{
		Destroy();
		mpGfx = apGfx;
		mpDevice = apDevice;

		const VkPhysicalDeviceLimits& limits = apDevice->GetProperties().limits;
		if(	limits.maxComputeWorkGroupInvocations < 256 ||
			CreatePass(mEdgePass, "AntiAliasingEdges", gpAntiAliasingEdgePass)==false ||
			CreatePass(mGroupNumPass, "AntiAliasingGroupNum", gpAntiAliasingGroupNumPass)==false ||
			CreatePass(mShapePass, "AntiAliasingShapes", gpAntiAliasingShapePass)==false ||
			CreatePass(mApplyPass, "AntiAliasingApply", gpAntiAliasingApplyPass)==false)
		{
			Destroy();
			return false;
		}
		if(CreateTemporalPasses()==false) Warning("Could not create the temporal part of the anti aliasing\n");
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanAntiAliasing::Destroy()
	{
		if(mpDevice==NULL) return;

		mpDevice->WaitIdle();
		DestroyBuffers();
		mEdgePass.Destroy();
		mGroupNumPass.Destroy();
		mShapePass.Destroy();
		mApplyPass.Destroy();
		mTemporalPass.Destroy();
		mTemporalCopyPass.Destroy();
		mpDevice = NULL;
		mpGfx = NULL;
	}

	//-----------------------------------------------------------------------

	void cVulkanAntiAliasing::Render(const cVector2l& avSize, iTexture *apColor, const cAntiAliasingCamera *apCamera)
	{
		if(mpDevice==NULL || mbNoMemory) return;

		VkImageView colorView = cVulkanTexture::GetStorageView(apColor, VK_FORMAT_R16G16B16A16_SFLOAT);
		if(!colorView)
		{
			if(mbFormatWarned==false) Warning("Anti aliasing needs a 64 bit RGBA texture\n");
			mbFormatWarned = true;
			return;
		}

		//Compute is not allowed while rendering
		mpGfx->EndRendering();
		VkCommandBuffer cmd = mpGfx->GetCommandBuffer();
		if(SetupBuffers(cmd, avSize)==false) return;

		//Only for the first view in a frame
		const bool bTemporal =	apCamera && mbTemporalActive && mTemporalCopyPass.IsCreated() && cVulkanTexture::GetStorageView(apCamera->mpDepth) &&
								(mbHistoryUsed==false || mlHistoryFrame != mpDevice->GetFrameCount());

		mpGfx->WriteFrameTimer(eVulkanFrameTimer_AntiAliasingStart);
		RenderSpatial(cmd, avSize, colorView, bTemporal);
		if(bTemporal) RenderTemporal(cmd, avSize, colorView, *apCamera);
		mpGfx->WriteFrameTimer(eVulkanFrameTimer_AntiAliasingEnd);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cVulkanAntiAliasing::RenderSpatial(VkCommandBuffer aCmd, const cVector2l& avSize, VkImageView aColorView, bool abMarkLines)
	{
		cAntiAliasingGpuFrame vFrames[2] = { { { avSize.x, avSize.y, 0, 0 } }, { { avSize.x, avSize.y, 1, abMarkLines ? 1 : 0 } } };
		cVulkanComputeResources resources;
		resources.SetImage(eAntiAliasingBinding_Color, aColorView);
		resources.SetImage(eAntiAliasingBinding_Edges, mEdgeImage.mView);
		resources.SetImage(eAntiAliasingBinding_FirstItem, mFirstItemImage.mView);
		resources.SetBuffer(eAntiAliasingBinding_Counters, mBuffer, 0, glCountersSize);
		for(int i=0; i<3; ++i) resources.SetBuffer(eAntiAliasingBinding_Lists + i, mBuffer, mvListOffset[i], mvListSize[i]);

		////////////////////////////
		// Edges
		const int lGroupSize = glQuadsPerGroup * 2;
		resources.SetConstants(&vFrames[0], sizeof(cAntiAliasingGpuFrame));
		mEdgePass.Dispatch(aCmd, resources, (unsigned int)(avSize.x + lGroupSize-1) / lGroupSize, (unsigned int)(avSize.y + lGroupSize-1) / lGroupSize);

		////////////////////////////
		// Shapes, and then the new colors
		cVulkanCompute *pPasses[2] = { &mShapePass, &mApplyPass };
		for(int i=0; i<2; ++i)
		{
			resources.SetConstants(&vFrames[i], sizeof(cAntiAliasingGpuFrame));
			cVulkanDevice::AddComputeBarrier(aCmd);
			mGroupNumPass.Dispatch(aCmd, resources, 1);
			mpGfx->FullBarrier();	//The number of groups is not read by a shader
			pPasses[i]->DispatchIndirect(aCmd, resources, mBuffer, 0);
		}

		mpGfx->FullBarrier();
	}

	//-----------------------------------------------------------------------

	void cVulkanAntiAliasing::RenderTemporal(VkCommandBuffer aCmd, const cVector2l& avSize, VkImageView aColorView, const cAntiAliasingCamera& aCamera)
	{
		VkImageView depthView = cVulkanTexture::GetStorageView(aCamera.mpDepth);

		//The history can only be used if it is from the last frame
		const unsigned int lFrame = mpDevice->GetFrameCount();
		const bool bHasHistory = mbHistoryUsed && mlHistoryFrame + 1 == lFrame && mvHistorySize == avSize;

		if(mvHistorySize != avSize)
		{
			for(int i=0; i<2; ++i) mvHistoryImage[i].Destroy(mpDevice);
			mbHistoryUsed = false;
			mvHistorySize = avSize;
			for(int i=0; i<2; ++i)
			{
				if(mvHistoryImage[i].Create(mpDevice, aCmd, avSize.x, avSize.y, 1, VK_FORMAT_R16G16B16A16_SFLOAT)) continue;

				Warning("There is no memory for the temporal part of the anti aliasing\n");
				mvHistorySize = cVector2l(0,0);
				mbTemporalActive = false;
				return;
			}
		}

		////////////////////////////
		// Set up data
		const cMatrixf mtxToHistory = cMath::MatrixMul(m_mtxHistoryView, cMath::MatrixInverse(aCamera.m_mtxView));
		cAntiAliasingTemporalGpuFrame frame = {};
		memcpy(frame.mvToHistory, mtxToHistory.v, sizeof(frame.mvToHistory));
		frame.mvFarPlane[0] = aCamera.mfFarPlane / aCamera.m_mtxProjection.m[0][0];
		frame.mvFarPlane[1] = aCamera.mfFarPlane / aCamera.m_mtxProjection.m[1][1];
		frame.mvFarPlane[2] = aCamera.mfFarPlane;
		frame.mvHistoryScale[0] = m_mtxHistoryProjection.m[0][0];
		frame.mvHistoryScale[1] = m_mtxHistoryProjection.m[1][1];
		frame.mvHistoryScale[2] = 1.0f / (float)avSize.x;
		frame.mvHistoryScale[3] = 1.0f / (float)avSize.y;
		frame.mvSize[0] = avSize.x;
		frame.mvSize[1] = avSize.y;
		frame.mvSize[2] = bHasHistory ? 1 : 0;

		cVulkanComputeResources resources;
		resources.SetConstants(&frame, sizeof(frame));
		resources.SetImage(eAntiAliasingTemporalBinding_Color, aColorView);
		resources.SetImage(eAntiAliasingTemporalBinding_Depth, depthView);
		resources.SetImage(eAntiAliasingTemporalBinding_History, mvHistoryImage[mlHistoryIdx].mView, mHistorySampler);
		resources.SetImage(eAntiAliasingTemporalBinding_NewHistory, mvHistoryImage[1 - mlHistoryIdx].mView);

		////////////////////////////
		// Render
		const unsigned int lGroupsX = (unsigned int)(avSize.x + 7) / 8;
		const unsigned int lGroupsY = (unsigned int)(avSize.y + 7) / 8;
		mTemporalPass.Dispatch(aCmd, resources, lGroupsX, lGroupsY);
		cVulkanDevice::AddComputeBarrier(aCmd);
		mTemporalCopyPass.Dispatch(aCmd, resources, lGroupsX, lGroupsY);
		mpGfx->FullBarrier();

		////////////////////////////
		// Save for the next frame
		mlHistoryIdx = 1 - mlHistoryIdx;
		mbHistoryUsed = true;
		mlHistoryFrame = lFrame;
		m_mtxHistoryView = aCamera.m_mtxView;
		m_mtxHistoryProjection = aCamera.m_mtxProjection;
	}

	//-----------------------------------------------------------------------

	bool cVulkanAntiAliasing::CreateTemporalPasses()
	{
		cVulkanComputeBinding vBindings[eAntiAliasingTemporalBinding_LastEnum];
		for(int i=0; i<eAntiAliasingTemporalBinding_LastEnum; ++i) vBindings[i] = cVulkanComputeBinding(i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
		vBindings[eAntiAliasingTemporalBinding_History].mType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;

		cVulkanSamplerKey samplerKey;
		samplerKey.mlMinFilter = VK_FILTER_LINEAR;
		samplerKey.mlMagFilter = VK_FILTER_LINEAR;
		for(int i=0; i<3; ++i) samplerKey.mlWrap[i] = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		mHistorySampler = mpGfx->GetSampler(samplerKey);

		const tString sCommon = gpAntiAliasingTemporalCommon;
		const unsigned int lSize = sizeof(cAntiAliasingTemporalGpuFrame);
		return	mTemporalPass.Create(mpDevice, mpGfx->GetShaderCompiler(), sCommon + gpAntiAliasingTemporalPass, "AntiAliasingTemporal", vBindings, eAntiAliasingTemporalBinding_LastEnum, lSize) &&
				mTemporalCopyPass.Create(mpDevice, mpGfx->GetShaderCompiler(), sCommon + gpAntiAliasingTemporalCopyPass, "AntiAliasingTemporalCopy", vBindings, eAntiAliasingTemporalBinding_LastEnum, lSize);
	}

	//-----------------------------------------------------------------------

	bool cVulkanAntiAliasing::CreatePass(cVulkanCompute& aPass, const tString& asName, const char *asSource)
	{
		cVulkanComputeBinding vBindings[eAntiAliasingBinding_LastEnum];
		for(int i=0; i<eAntiAliasingBinding_LastEnum; ++i)
		{
			vBindings[i] = cVulkanComputeBinding(i, i < eAntiAliasingBinding_Counters ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
		}
		return aPass.Create(mpDevice, mpGfx->GetShaderCompiler(), tString(gpAntiAliasingCommon) + asSource, asName,
							vBindings, eAntiAliasingBinding_LastEnum, sizeof(cAntiAliasingGpuFrame));
	}

	//-----------------------------------------------------------------------

	bool cVulkanAntiAliasing::SetupBuffers(VkCommandBuffer aCmd, const cVector2l& avSize)
	{
		if(mBuffer && avSize.x <= mvBufferSize.x && avSize.y <= mvBufferSize.y) return true;

		DestroyBuffers();
		mvBufferSize = cVector2l(cMath::Max(avSize.x, mvBufferSize.x), cMath::Max(avSize.y, mvBufferSize.y));
		const cVector2l vQuads((mvBufferSize.x + 1) / 2, (mvBufferSize.y + 1) / 2);
		const VkDeviceSize lQuadNum = (VkDeviceSize)vQuads.x * (VkDeviceSize)vQuads.y;

		////////////////////////////
		// All lists are in the same buffer. It is far from full in a normal picture, and if it gets full then some edges are not smoothed.
		const VkDeviceSize lAlign = (VkDeviceSize)cMath::Max((int)mpDevice->GetProperties().limits.minStorageBufferOffsetAlignment, glCountersSize);
		mvListSize[0] = lQuadNum * 4;
		mvListSize[1] = lQuadNum * 4;
		mvListSize[2] = lQuadNum * 2 * 8;
		VkDeviceSize lSize = lAlign;
		for(int i=0; i<3; ++i)
		{
			mvListOffset[i] = lSize;
			lSize += (mvListSize[i] + lAlign-1) / lAlign * lAlign;
		}

		const VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		if(	mpDevice->CreateDeviceBuffer(lSize, usage, &mBuffer, &mpBufferAlloc)==false ||
			mEdgeImage.Create(mpDevice, aCmd, vQuads.x, vQuads.y * 2, 1, VK_FORMAT_R8_UINT)==false ||
			mFirstItemImage.Create(mpDevice, aCmd, vQuads.x, vQuads.y, 1, VK_FORMAT_R32_UINT)==false)
		{
			Warning("Anti aliasing is not used, there is no memory for it\n");
			DestroyBuffers();
			mbNoMemory = true;
			return false;
		}

		vkCmdFillBuffer(aCmd, mBuffer, 0, glCountersSize, 0);
		cVulkanDevice::AddFullBarrier(aCmd);
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanAntiAliasing::DestroyBuffers()
	{
		mEdgeImage.Destroy(mpDevice);
		mFirstItemImage.Destroy(mpDevice);
		mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)mBuffer, mpBufferAlloc);
		mBuffer = VK_NULL_HANDLE;
		mpBufferAlloc = NULL;

		for(int i=0; i<2; ++i) mvHistoryImage[i].Destroy(mpDevice);
		mvHistorySize = cVector2l(0,0);
		mbHistoryUsed = false;
	}

	//-----------------------------------------------------------------------

}
