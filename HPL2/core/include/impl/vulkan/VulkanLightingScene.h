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

#ifndef HPL_VULKAN_LIGHTING_SCENE_H
#define HPL_VULKAN_LIGHTING_SCENE_H

#include <vulkan/vulkan.h>

#include "graphics/Lighting.h"
#include "impl/vulkan/VulkanDevice.h"

#include <map>
#include <vector>

namespace hpl {

	//-----------------------------------------

	class cVulkanFrameAlloc
	{
	public:
		VkBuffer mBuffer;
		VkDeviceSize mlOffset;
		VkDeviceAddress mlAddress;
		void *mpData;			//NULL for GPU only memory
	};

	/**
	 * Memory that is only used for one frame. Grows when needed and then keeps the size.
	 */
	class cVulkanFrameMemory
	{
	public:
		cVulkanFrameMemory();

		void Init(cVulkanDevice *apDevice, VkBufferUsageFlags aUsage, bool abMapped);
		void Destroy();

		/**
		 * Starts over from the beginning of the memory.
		 */
		void Reset(){ mlUsed = 0;}
		bool Alloc(VkDeviceSize alSize, VkDeviceSize alAlign, cVulkanFrameAlloc *apAlloc);

	private:
		cVulkanDevice *mpDevice;
		VkBufferUsageFlags mUsage;
		bool mbMapped;

		VkBuffer mBuffer;
		void *mpAllocation;
		unsigned char *mpData;
		VkDeviceAddress mlAddress;
		VkDeviceSize mlSize;
		VkDeviceSize mlUsed;
	};

	//-----------------------------------------

	enum eLightingRayMask
	{
		eLightingRayMask_Shadow = 1,	//Seen by shadow rays
		eLightingRayMask_Light = 2,		//Seen by the rays that gather indirect light
	};

	//-----------------------------------------

	/**
	 * Geometry of one mesh that rays can hit: a hardware acceleration structure, or a BVH when tracing in software.
	 */
	class cVulkanSceneMesh
	{
	public:
		cVulkanSceneMesh();

		unsigned int mlVersion;
		unsigned int mlLastUsedFrame;
		bool mbValid;				//False if there is nothing to hit
		bool mbAnimated;
		int mlRefitCount;

		cVector3f mvMin;
		cVector3f mvMax;

		//Normal and color of each triangle
		VkBuffer mSurfaceBuffer;
		void *mpSurfaceAlloc;

		//Hardware tracing
		VkAccelerationStructureKHR mStructure;
		VkBuffer mStructureBuffer;
		void *mpStructureAlloc;
		VkDeviceAddress mlStructureAddress;

		//Software tracing
		VkBuffer mNodeBuffer;
		void *mpNodeAlloc;
		VkBuffer mTriangleBuffer;
		void *mpTriangleAlloc;
	};

	typedef std::map<unsigned int, cVulkanSceneMesh> tVulkanSceneMeshMap;
	typedef tVulkanSceneMeshMap::iterator tVulkanSceneMeshMapIt;

	//-----------------------------------------

	/**
	 * Same layout as cInstance in the shaders, 112 bytes.
	 */
	class cVulkanSceneInstance
	{
	public:
		float mvWorldToObject[12];		//3 rows
		VkDeviceAddress mlSurfaces;
		VkDeviceAddress mlNodes;
		VkDeviceAddress mlTriangles;
		unsigned int mlRayMask;
		unsigned int mlPadding;
		float mvMin[4];					//World space bounds, only set when tracing in software
		float mvMax[4];
	};

	//-----------------------------------------

	/**
	 * The geometry that lighting rays are traced against.
	 * Each mesh is built once. Moving an object only changes the transform of its instance, and the (small)
	 * top level structure with all instances is built again every frame. Nothing here waits for the GPU.
	 */
	class cVulkanLightingScene
	{
	public:
		cVulkanLightingScene();
		~cVulkanLightingScene();

		bool Init(cVulkanDevice *apDevice, bool abSoftware);
		void Destroy();

		bool IsSoftware(){ return mbSoftware;}

		/**
		 * Removes all geometry and sets new static geometry. Not to be called between BeginFrame and Build.
		 */
		void SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleNum);

		/**
		 * Call when recording of the frame has started.
		 */
		void BeginFrame();
		void AddObject(const cLightingMesh& aMesh, const cMatrixf& a_mtxWorld, bool abCastShadows);
		/**
		 * Records the copies and builds needed before rays can be traced. Not allowed while rendering.
		 */
		bool Build(VkCommandBuffer aCmd);

		/**
		 * Memory the CPU writes and the GPU reads this frame.
		 */
		bool AllocUpload(VkDeviceSize alSize, VkDeviceSize alAlign, cVulkanFrameAlloc *apAlloc);

		//Valid after Build
		VkAccelerationStructureKHR GetTopLevel(){ return mTopLevel;}
		const cVulkanFrameAlloc& GetInstanceData(){ return mInstanceData;}
		int GetInstanceNum(){ return (int)mvInstances.size();}
		VkDeviceSize GetInstanceDataSize(){ return (mvInstances.empty() ? 1 : mvInstances.size()) * sizeof(cVulkanSceneInstance);}

		int GetMeshNum(){ return (int)m_mapMeshes.size();}

	private:
		/**
		 * Vertices of a mesh, with one color or one for each triangle
		 */
		class cMeshSource
		{
		public:
			const float *mpPositions;
			int mlPositionStride;
			const float *mpNormals;				//May be NULL
			int mlVertexNum;
			const unsigned int *mpIndices;		//NULL if each 3 vertices is a triangle
			int mlTriangleNum;
			const float *mpAlbedo;
			bool mbAlbedoPerTriangle;

			unsigned int GetIndex(int alIdx) const { return mpIndices ? mpIndices[alIdx] : (unsigned int)alIdx;}
			cVector3f GetPosition(int alIdx) const;
			cVector3f GetNormal(int alIdx) const;
		};

		class cCopy
		{
		public:
			VkBuffer mSrc;
			VkBuffer mDest;
			VkBufferCopy mRegion;
		};

		class cStructureBuild
		{
		public:
			VkAccelerationStructureGeometryKHR mGeometry;
			VkAccelerationStructureBuildGeometryInfoKHR mInfo;
			VkAccelerationStructureBuildRangeInfoKHR mRange;
		};

		bool LoadFunctions();

		bool CreateMesh(cVulkanSceneMesh& aMesh, const cMeshSource& aSource);
		bool CreateSurfaces(cVulkanSceneMesh& aMesh, const cMeshSource& aSource);
		bool CreateBvh(cVulkanSceneMesh& aMesh, const cMeshSource& aSource);
		void DestroyMesh(cVulkanSceneMesh& aMesh);
		void DestroyAllMeshes();
		void DestroyUnusedMeshes();
		/**
		 * Adds a build of the acceleration structure of a mesh to this frame.
		 * \param abRefit if the triangles of the existing structure are to be moved, a lot faster than making a new one.
		 */
		bool AddStructureBuild(cVulkanSceneMesh& aMesh, const cMeshSource& aSource, bool abRefit);

		/**
		 * A GPU only buffer that is filled with the data before rays are traced.
		 */
		bool CreateStaticBuffer(const void *apData, VkDeviceSize alSize, VkBuffer *apBuffer, void **apAlloc);
		bool CreateStructure(	VkAccelerationStructureTypeKHR aType, VkDeviceSize alSize,
								VkAccelerationStructureKHR *apStructure, VkBuffer *apBuffer, void **apAlloc);

		void AddInstance(const cVulkanSceneMesh& aMesh, const cMatrixf& a_mtxWorld, unsigned int alRayMask);
		bool BuildTopLevel(VkCommandBuffer aCmd);

		cVulkanDevice *mpDevice;
		bool mbSoftware;
		unsigned int mlFrameCount;

		tVulkanSceneMeshMap m_mapMeshes;
		cVulkanSceneMesh mvStaticMeshes[2];		//0 = does not cast shadows, 1 = does

		cVulkanFrameMemory mvUploadMemory[kVulkanMaxFramesInFlight];
		cVulkanFrameMemory mScratchMemory;		//Only used by the GPU, so the frames can share it
		VkDeviceSize mlScratchAlign;

		std::vector<cCopy> mvCopies;
		std::vector<cStructureBuild> mvBuilds;
		std::vector<cVulkanSceneInstance> mvInstances;
		std::vector<VkAccelerationStructureInstanceKHR> mvTopLevelInstances;
		cVulkanFrameAlloc mInstanceData;

		VkAccelerationStructureKHR mTopLevel;
		VkBuffer mTopLevelBuffer;
		void *mpTopLevelAlloc;
		unsigned int mlTopLevelCapacity;
		VkDeviceSize mlTopLevelScratchSize;

		PFN_vkCreateAccelerationStructureKHR mpCreateAccelerationStructure;
		PFN_vkGetAccelerationStructureBuildSizesKHR mpGetBuildSizes;
		PFN_vkCmdBuildAccelerationStructuresKHR mpCmdBuild;
		PFN_vkGetAccelerationStructureDeviceAddressKHR mpGetStructureAddress;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_LIGHTING_SCENE_H
