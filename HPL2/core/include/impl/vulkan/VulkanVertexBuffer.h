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

#ifndef HPL_VULKAN_VERTEX_BUFFER_H
#define HPL_VULKAN_VERTEX_BUFFER_H

#include <vulkan/vulkan.h>

#include "impl/VertexBufferOpenGL.h"

namespace hpl {

	//-----------------------------------------

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	/**
	 * Keeps the CPU arrays of the OpenGL base class and mirrors them in GPU memory.
	 * Static buffers get their own buffer (a new one each update), dynamic and stream buffers are
	 * written to the frame's ring buffer, and again from the CPU arrays if drawn in a later frame.
	 */
	class cVulkanVertexBuffer : public iVertexBufferOpenGL
	{
	public:
		cVulkanVertexBuffer(cLowLevelGraphicsVulkan* apGfx, eVertexBufferType aType,
							eVertexBufferDrawType aDrawType,eVertexBufferUsageType aUsageType,
							int alReserveVtxSize,int alReserveIdxSize);
		~cVulkanVertexBuffer();

		void UpdateData(tVertexElementFlag aTypes, bool abIndices);

		/**
		 * The base class version makes an OpenGL buffer, which can not be used without an OpenGL context.
		 */
		iVertexBuffer* CreateCopy(	eVertexBufferType aType, eVertexBufferUsageType aUsageType,
									tVertexElementFlag alVtxToCopy);

		void Draw(eVertexBufferDrawType aDrawType = eVertexBufferDrawType_LastEnum);
		void DrawIndices(unsigned int *apIndices, int alCount,
						eVertexBufferDrawType aDrawType = eVertexBufferDrawType_LastEnum);

		void Bind();
		void UnBind();

	private:
		void CompileSpecific();
		iVertexBufferOpenGL* CreateDataCopy(tVertexElementFlag aFlags, eVertexBufferDrawType aDrawType,
											eVertexBufferUsageType aUsageType,
											int alReserveVtxSize,int alReserveIdxSize);

		bool IsStatic(){ return mUsageType == eVertexBufferUsageType_Static;}
		/**
		 * Places each element array and then the indices one after another. Returns the total size.
		 */
		VkDeviceSize UpdateLayout();
		void CopyData(void *apDest);
		void UploadStatic();
		void UploadToRing();
		void DestroyStatic();
		void GetVertexInput(class cVulkanVertexInput *apInput);

		cLowLevelGraphicsVulkan *mpGfx;

		//One buffer holding all element arrays and the indices
		VkBuffer mBuffer;
		void *mpAlloc;
		VkDeviceSize mlBaseOffset;		//Where the data starts in the buffer, only used in the ring
		std::vector<VkDeviceSize> mvElementOffset;
		VkDeviceSize mlIndexOffset;

		unsigned long long mlRingGeneration;	//When a dynamic buffer was written to the ring, 0 if it has to be written again
		bool mbCompiled;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_VERTEX_BUFFER_H
