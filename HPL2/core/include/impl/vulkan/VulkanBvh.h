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

#ifndef HPL_VULKAN_BVH_H
#define HPL_VULKAN_BVH_H

#include <vector>

namespace hpl {

	//-----------------------------------------

	/**
	 * One triangle in the lighting BVH. Each vertex has a float4 stride (48 bytes) so the
	 * compute shader can load it with vec4 reads.
	 */
	class cVulkanBvhTriangle
	{
	public:
		float mvP0[4];
		float mvP1[4];
		float mvP2[4];
	};

	//-----------------------------------------

	/**
	 * BVH node, 48 bytes. Leaf nodes have mlTriangleCount > 0 and mlLeft = first triangle.
	 * Internal nodes have mlTriangleCount == 0, mlLeft = left child, mlRight = right child.
	 */
	class cVulkanBvhNode
	{
	public:
		float mvMin[3];
		int mlLeft;
		float mvMax[3];
		int mlRight;
		int mlTriangleCount;
		int mlPadding[3];
	};

	//-----------------------------------------

	/**
	 * Static triangle BVH shared by the software traversal compute shader and the CPU reference.
	 */
	class cVulkanBvh
	{
	public:
		cVulkanBvh();

		void Clear();
		bool Build(const cVulkanBvhTriangle *apTriangles, int alTriangleCount);

		/**
		 * CPU nearest-hit test, used as the reference for the software and ray-query paths.
		 */
		bool TraceRay(const float avOrigin[3], const float avDir[3], float afTMax, float *apfHitT, int *aplTriangle) const;

		int GetNodeCount() const { return (int)mvNodes.size(); }
		int GetTriangleCount() const { return (int)mvTriangles.size(); }
		const cVulkanBvhNode* GetNodes() const { return mvNodes.empty() ? NULL : &mvNodes[0]; }
		const cVulkanBvhTriangle* GetTriangles() const { return mvTriangles.empty() ? NULL : &mvTriangles[0]; }
		void GetBounds(float apMin[3], float apMax[3]) const;

	private:
		int BuildNode(int alStart, int alCount);

		std::vector<cVulkanBvhNode> mvNodes;
		std::vector<cVulkanBvhTriangle> mvTriangles;
		std::vector<cVulkanBvhTriangle> mvSourceTriangles;
		std::vector<int> mvIndices;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_BVH_H
