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

#include "impl/vulkan/VulkanBvh.h"

#include <algorithm>
#include <cmath>
#include <string.h>

namespace hpl {

	//-----------------------------------------------------------------------

	static inline float BvhMin(float a, float b){ return a < b ? a : b; }
	static inline float BvhMax(float a, float b){ return a > b ? a : b; }

	static inline float GetCentroid(const cVulkanBvhTriangle &aTri, int alAxis)
	{
		return (aTri.mvP0[alAxis] + aTri.mvP1[alAxis] + aTri.mvP2[alAxis]) * (1.0f / 3.0f);
	}

	//Slab test, returns true if the ray intersects the box before afTMax.
	static bool RayBox(const float avOrigin[3], const float avInvDir[3], const cVulkanBvhNode &aNode, float afTMax, float &afNear)
	{
		float fTMin = 0.0001f;
		float fTMax = afTMax;

		for(int i=0; i<3; ++i)
		{
			float fT0 = (aNode.mvMin[i] - avOrigin[i]) * avInvDir[i];
			float fT1 = (aNode.mvMax[i] - avOrigin[i]) * avInvDir[i];
			if(fT0 > fT1) { float t = fT0; fT0 = fT1; fT1 = t; }
			if(fT0 > fTMin) fTMin = fT0;
			if(fT1 < fTMax) fTMax = fT1;
			if(fTMax < fTMin) return false;
		}
		afNear = fTMin;
		return true;
	}

	static bool RayTriangle(const cVulkanBvhTriangle &aTri, const float avOrigin[3], const float avDir[3],
							float afTMin, float afTMax, float &afT)
	{
		float vE1[3] = { aTri.mvP1[0] - aTri.mvP0[0], aTri.mvP1[1] - aTri.mvP0[1], aTri.mvP1[2] - aTri.mvP0[2] };
		float vE2[3] = { aTri.mvP2[0] - aTri.mvP0[0], aTri.mvP2[1] - aTri.mvP0[1], aTri.mvP2[2] - aTri.mvP0[2] };

		float vP[3] = { avDir[1]*vE2[2] - avDir[2]*vE2[1], avDir[2]*vE2[0] - avDir[0]*vE2[2], avDir[0]*vE2[1] - avDir[1]*vE2[0] };
		float fDet = vE1[0]*vP[0] + vE1[1]*vP[1] + vE1[2]*vP[2];
		if(fabs(fDet) < 1e-8f) return false;

		float fInvDet = 1.0f / fDet;
		float vT[3] = { avOrigin[0] - aTri.mvP0[0], avOrigin[1] - aTri.mvP0[1], avOrigin[2] - aTri.mvP0[2] };
		float fU = (vT[0]*vP[0] + vT[1]*vP[1] + vT[2]*vP[2]) * fInvDet;
		if(fU < 0.0f || fU > 1.0f) return false;

		float vQ[3] = { vT[1]*vE1[2] - vT[2]*vE1[1], vT[2]*vE1[0] - vT[0]*vE1[2], vT[0]*vE1[1] - vT[1]*vE1[0] };
		float fV = (avDir[0]*vQ[0] + avDir[1]*vQ[1] + avDir[2]*vQ[2]) * fInvDet;
		if(fV < 0.0f || fU + fV > 1.0f) return false;

		float fT = (vE2[0]*vQ[0] + vE2[1]*vQ[1] + vE2[2]*vQ[2]) * fInvDet;
		if(fT < afTMin || fT > afTMax) return false;

		afT = fT;
		return true;
	}

	//-----------------------------------------------------------------------

	cVulkanBvh::cVulkanBvh()
	{
	}

	//-----------------------------------------------------------------------

	void cVulkanBvh::Clear()
	{
		mvNodes.clear();
		mvTriangles.clear();
		mvSourceTriangles.clear();
		mvIndices.clear();
	}

	//-----------------------------------------------------------------------

	int cVulkanBvh::BuildNode(int alStart, int alCount)
	{
		float vMin[3] = { 1e30f, 1e30f, 1e30f };
		float vMax[3] = { -1e30f, -1e30f, -1e30f };
		float vCentroidMin[3] = { 1e30f, 1e30f, 1e30f };
		float vCentroidMax[3] = { -1e30f, -1e30f, -1e30f };

		for(int i=0; i<alCount; ++i)
		{
			const cVulkanBvhTriangle &tri = mvSourceTriangles[mvIndices[alStart + i]];
			for(int a=0; a<3; ++a)
			{
				vMin[a] = BvhMin(vMin[a], BvhMin(tri.mvP0[a], BvhMin(tri.mvP1[a], tri.mvP2[a])));
				vMax[a] = BvhMax(vMax[a], BvhMax(tri.mvP0[a], BvhMax(tri.mvP1[a], tri.mvP2[a])));
				float fC = GetCentroid(tri, a);
				vCentroidMin[a] = BvhMin(vCentroidMin[a], fC);
				vCentroidMax[a] = BvhMax(vCentroidMax[a], fC);
			}
		}

		int lNodeIdx = (int)mvNodes.size();
		cVulkanBvhNode node;
		memset(&node, 0, sizeof(node));
		for(int a=0; a<3; ++a)
		{
			node.mvMin[a] = vMin[a];
			node.mvMax[a] = vMax[a];
		}
		node.mlLeft = -1;
		node.mlRight = -1;
		node.mlTriangleCount = 0;
		mvNodes.push_back(node);

		if(alCount <= 4)
		{
			int lFirst = (int)mvTriangles.size();
			for(int i=0; i<alCount; ++i) mvTriangles.push_back(mvSourceTriangles[mvIndices[alStart + i]]);
			mvNodes[lNodeIdx].mlLeft = lFirst;
			mvNodes[lNodeIdx].mlTriangleCount = alCount;
			return lNodeIdx;
		}

		//Split on the longest centroid extent
		int lAxis = 0;
		float fBestExtent = vCentroidMax[0] - vCentroidMin[0];
		for(int a=1; a<3; ++a)
		{
			float fExtent = vCentroidMax[a] - vCentroidMin[a];
			if(fExtent > fBestExtent)
			{
				fBestExtent = fExtent;
				lAxis = a;
			}
		}

		if(fBestExtent <= 1e-6f)
		{
			//All centroids equal, make a leaf
			int lFirst = (int)mvTriangles.size();
			for(int i=0; i<alCount; ++i) mvTriangles.push_back(mvSourceTriangles[mvIndices[alStart + i]]);
			mvNodes[lNodeIdx].mlLeft = lFirst;
			mvNodes[lNodeIdx].mlTriangleCount = alCount;
			return lNodeIdx;
		}

		int lMid = alCount / 2;
		std::nth_element(mvIndices.begin() + alStart, mvIndices.begin() + alStart + lMid, mvIndices.begin() + alStart + alCount,
							[this, lAxis](int a, int b)
							{
								return GetCentroid(mvSourceTriangles[a], lAxis) < GetCentroid(mvSourceTriangles[b], lAxis);
							});

		int lLeft = BuildNode(alStart, lMid);
		int lRight = BuildNode(alStart + lMid, alCount - lMid);
		mvNodes[lNodeIdx].mlLeft = lLeft;
		mvNodes[lNodeIdx].mlRight = lRight;
		return lNodeIdx;
	}

	//-----------------------------------------------------------------------

	bool cVulkanBvh::Build(const cVulkanBvhTriangle *apTriangles, int alTriangleCount)
	{
		Clear();
		if(apTriangles==NULL || alTriangleCount <= 0) return false;

		mvSourceTriangles.assign(apTriangles, apTriangles + alTriangleCount);
		mvIndices.resize(alTriangleCount);
		for(int i=0; i<alTriangleCount; ++i) mvIndices[i] = i;

		mvNodes.reserve(alTriangleCount * 2);
		mvTriangles.reserve(alTriangleCount);
		BuildNode(0, alTriangleCount);

		mvSourceTriangles.clear();
		mvSourceTriangles.shrink_to_fit();
		mvIndices.clear();
		mvIndices.shrink_to_fit();
		return mvNodes.empty()==false;
	}

	//-----------------------------------------------------------------------

	bool cVulkanBvh::TraceRay(const float avOrigin[3], const float avDir[3], float afTMax, float *apfHitT, int *aplTriangle) const
	{
		if(mvNodes.empty()) return false;

		float avInvDir[3];
		for(int i=0; i<3; ++i) avInvDir[i] = fabs(avDir[i]) > 1e-12f ? 1.0f / avDir[i] : (avDir[i] >= 0.0f ? 1e12f : -1e12f);

		float fBestT = afTMax;
		int lBestTri = -1;

		int vStack[64];
		int lStackCount = 0;
		vStack[lStackCount++] = 0;

		while(lStackCount > 0)
		{
			int lNodeIdx = vStack[--lStackCount];
			const cVulkanBvhNode &node = mvNodes[lNodeIdx];
			float fNear = 0.0f;
			if(RayBox(avOrigin, avInvDir, node, fBestT, fNear)==false) continue;

			if(node.mlTriangleCount > 0)
			{
				for(int i=0; i<node.mlTriangleCount; ++i)
				{
					int lTri = node.mlLeft + i;
					float fT = fBestT;
					if(RayTriangle(mvTriangles[lTri], avOrigin, avDir, 0.0001f, fBestT, fT) && fT < fBestT)
					{
						fBestT = fT;
						lBestTri = lTri;
					}
				}
			}
			else
			{
				if(node.mlLeft >= 0 && lStackCount < 64) vStack[lStackCount++] = node.mlLeft;
				if(node.mlRight >= 0 && lStackCount < 64) vStack[lStackCount++] = node.mlRight;
			}
		}

		if(lBestTri < 0) return false;
		if(apfHitT) *apfHitT = fBestT;
		if(aplTriangle) *aplTriangle = lBestTri;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanBvh::GetBounds(float apMin[3], float apMax[3]) const
	{
		if(mvNodes.empty())
		{
			for(int i=0; i<3; ++i) { apMin[i] = 0.0f; apMax[i] = 0.0f; }
			return;
		}
		for(int i=0; i<3; ++i)
		{
			apMin[i] = mvNodes[0].mvMin[i];
			apMax[i] = mvNodes[0].mvMax[i];
		}
	}

	//-----------------------------------------------------------------------

}
