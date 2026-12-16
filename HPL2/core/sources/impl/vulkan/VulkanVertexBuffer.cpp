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

#include "impl/vulkan/VulkanVertexBuffer.h"
#include "impl/vulkan/LowLevelGraphicsVulkan.h"

#include "system/LowLevelSystem.h"

#include <vma/vk_mem_alloc.h>

#include <cstring>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// HELPERS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static int GetAttribLocation(eVertexBufferElement aElement)
	{
		switch(aElement)
		{
		case eVertexBufferElement_Position:	return kVulkanAttrib_Position;
		case eVertexBufferElement_Normal:	return kVulkanAttrib_Normal;
		case eVertexBufferElement_Color0:	return kVulkanAttrib_Color0;
		case eVertexBufferElement_Color1:	return kVulkanAttrib_Color1;
		}
		int lUnit = GetVertexElementTextureUnit(aElement);
		if(lUnit >= 0 && lUnit <= 4) return kVulkanAttrib_Texture0 + lUnit;
		return -1;
	}

	static VkFormat GetAttribFormat(eVertexBufferElementFormat aFormat, int alComponents)
	{
		if(aFormat == eVertexBufferElementFormat_Float)
		{
			switch(alComponents)
			{
			case 1: return VK_FORMAT_R32_SFLOAT;
			case 2: return VK_FORMAT_R32G32_SFLOAT;
			case 3: return VK_FORMAT_R32G32B32_SFLOAT;
			case 4: return VK_FORMAT_R32G32B32A32_SFLOAT;
			}
		}
		else if(aFormat == eVertexBufferElementFormat_Byte)
		{
			//Like glColorPointer with unsigned bytes: normalized
			switch(alComponents)
			{
			case 1: return VK_FORMAT_R8_UNORM;
			case 2: return VK_FORMAT_R8G8_UNORM;
			case 4: return VK_FORMAT_R8G8B8A8_UNORM;
			}
		}
		return VK_FORMAT_UNDEFINED;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanVertexBuffer::cVulkanVertexBuffer(cLowLevelGraphicsVulkan* apGfx, eVertexBufferType aType,
											 eVertexBufferDrawType aDrawType,eVertexBufferUsageType aUsageType,
											 int alReserveVtxSize,int alReserveIdxSize) :
		iVertexBufferOpenGL(apGfx, aType, aDrawType, aUsageType, alReserveVtxSize, alReserveIdxSize)
	{
		mpGfx = apGfx;
		mBuffer = VK_NULL_HANDLE;
		mpAlloc = NULL;
		mlIndexOffset = 0;
		mlRingFrame = (unsigned long long)-1;
		mlRingGeneration = (unsigned long long)-1;
		mbCompiled = false;
	}

	cVulkanVertexBuffer::~cVulkanVertexBuffer()
	{
		DestroyStatic();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::UpdateData(tVertexElementFlag aTypes, bool abIndices)
	{
		if(mbCompiled==false) return;

		if(IsStatic())
		{
			//A new buffer, draws already recorded keep the old one until the GPU is done
			UploadStatic();
		}
		else
		{
			//Written to the ring when drawn
			mlRingFrame = (unsigned long long)-1;
		}
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::Draw(eVertexBufferDrawType aDrawType)
	{
		if(mbCompiled==false) return;

		eVertexBufferDrawType drawType = aDrawType == eVertexBufferDrawType_LastEnum ? mDrawType : aDrawType;
		int lCount = mlElementNum;
		if(mlElementNum<0) lCount = GetIndexNum();
		if(lCount <= 0) return;

		cVulkanVertexInput input;
		GetVertexInput(&input);

		//Quads and line loops have no Vulkan topology, their indices are rebuilt
		if(drawType == eVertexBufferDrawType_Quad || drawType == eVertexBufferDrawType_LineLoop)
		{
			DrawIndices(&mvIndexArray[0], lCount, drawType);
			return;
		}

		mpGfx->Draw(input, drawType, mBuffer, mlIndexOffset, (unsigned int)lCount);
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::DrawIndices(unsigned int *apIndices, int alCount, eVertexBufferDrawType aDrawType)
	{
		if(mbCompiled==false || alCount <= 0) return;

		eVertexBufferDrawType drawType = aDrawType == eVertexBufferDrawType_LastEnum ? mDrawType : aDrawType;

		cVulkanVertexInput input;
		GetVertexInput(&input);

		//Indices from the CPU, put in the ring (converted for quads and line loops)
		std::vector<unsigned int> vConverted;
		const unsigned int *pIndices = apIndices;
		int lCount = alCount;
		if(drawType == eVertexBufferDrawType_Quad)
		{
			for(int i=0; i+3<alCount; i+=4)
			{
				vConverted.push_back(apIndices[i]); vConverted.push_back(apIndices[i+1]); vConverted.push_back(apIndices[i+2]);
				vConverted.push_back(apIndices[i]); vConverted.push_back(apIndices[i+2]); vConverted.push_back(apIndices[i+3]);
			}
			drawType = eVertexBufferDrawType_Tri;
		}
		else if(drawType == eVertexBufferDrawType_LineLoop)
		{
			vConverted.assign(apIndices, apIndices + alCount);
			vConverted.push_back(apIndices[0]);
			drawType = eVertexBufferDrawType_LineStrip;
		}
		if(vConverted.empty()==false)
		{
			pIndices = &vConverted[0];
			lCount = (int)vConverted.size();
		}
		if(lCount <= 0) return;

		cVulkanRingAlloc ring = mpGfx->AllocRing(lCount*sizeof(unsigned int), 4);
		memcpy(ring.mpData, pIndices, lCount*sizeof(unsigned int));

		mpGfx->Draw(input, drawType, ring.mBuffer, ring.mlOffset, (unsigned int)lCount);
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::Bind()
	{
		//Nothing, Draw uses this buffer's own data
	}

	void cVulkanVertexBuffer::UnBind()
	{
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::CompileSpecific()
	{
		mbCompiled = true;
		if(IsStatic()) UploadStatic();
		else mlRingFrame = (unsigned long long)-1;
	}

	//-----------------------------------------------------------------------

	iVertexBufferOpenGL* cVulkanVertexBuffer::CreateDataCopy(	tVertexElementFlag aFlags, eVertexBufferDrawType aDrawType,
																eVertexBufferUsageType aUsageType,
																int alReserveVtxSize,int alReserveIdxSize)
	{
		return hplNew(cVulkanVertexBuffer, (mpGfx, mType, aDrawType, aUsageType, alReserveVtxSize, alReserveIdxSize));
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::UploadStatic()
	{
		DestroyStatic();

		////////////////////////////
		// Layout: each element array, then the indices
		mvElementOffset.resize(mvElementArrays.size());
		VkDeviceSize lSize = 0;
		for(size_t i=0; i<mvElementArrays.size(); ++i)
		{
			cVtxBufferGLElementArray *pElement = mvElementArrays[i];
			mvElementOffset[i] = lSize;
			lSize += (VkDeviceSize)pElement->Size() * GetVertexFormatByteSize(pElement->mFormat);
			lSize = (lSize + 15) & ~(VkDeviceSize)15;
		}
		mlIndexOffset = lSize;
		lSize += (VkDeviceSize)mvIndexArray.size() * sizeof(unsigned int);
		if(lSize == 0) lSize = 16;

		////////////////////////////
		// Host visible device memory, written directly
		VkBufferCreateInfo bufferInfo = {};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = lSize;
		bufferInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;

		VmaAllocationCreateInfo allocInfo = {};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

		VmaAllocation alloc = NULL;
		VmaAllocationInfo mapped;
		if(vmaCreateBuffer(mpGfx->GetDevice()->GetAllocator(), &bufferInfo, &allocInfo, &mBuffer, &alloc, &mapped) != VK_SUCCESS)
		{
			Error("Could not create Vulkan vertex buffer (%d bytes)\n", (int)lSize);
			mBuffer = VK_NULL_HANDLE;
			return;
		}
		mpAlloc = alloc;

		unsigned char *pData = (unsigned char*)mapped.pMappedData;
		for(size_t i=0; i<mvElementArrays.size(); ++i)
		{
			cVtxBufferGLElementArray *pElement = mvElementArrays[i];
			size_t lBytes = pElement->Size() * GetVertexFormatByteSize(pElement->mFormat);
			if(lBytes) memcpy(pData + mvElementOffset[i], pElement->GetArrayPtr(), lBytes);
		}
		if(mvIndexArray.empty()==false)
			memcpy(pData + mlIndexOffset, &mvIndexArray[0], mvIndexArray.size()*sizeof(unsigned int));

		vmaFlushAllocation(mpGfx->GetDevice()->GetAllocator(), alloc, 0, VK_WHOLE_SIZE);
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::UploadToRing()
	{
		VkDeviceSize lSize = 0;
		mvElementOffset.resize(mvElementArrays.size());
		for(size_t i=0; i<mvElementArrays.size(); ++i)
		{
			cVtxBufferGLElementArray *pElement = mvElementArrays[i];
			mvElementOffset[i] = lSize;
			lSize += (VkDeviceSize)pElement->Size() * GetVertexFormatByteSize(pElement->mFormat);
			lSize = (lSize + 15) & ~(VkDeviceSize)15;
		}
		VkDeviceSize lIndexOffset = lSize;
		lSize += (VkDeviceSize)mvIndexArray.size() * sizeof(unsigned int);
		if(lSize == 0) lSize = 16;

		cVulkanRingAlloc ring = mpGfx->AllocRing(lSize, 16);
		unsigned char *pData = (unsigned char*)ring.mpData;
		for(size_t i=0; i<mvElementArrays.size(); ++i)
		{
			cVtxBufferGLElementArray *pElement = mvElementArrays[i];
			size_t lBytes = pElement->Size() * GetVertexFormatByteSize(pElement->mFormat);
			if(lBytes) memcpy(pData + mvElementOffset[i], pElement->GetArrayPtr(), lBytes);
			mvElementOffset[i] += ring.mlOffset;
		}
		if(mvIndexArray.empty()==false)
			memcpy(pData + lIndexOffset, &mvIndexArray[0], mvIndexArray.size()*sizeof(unsigned int));

		mBuffer = ring.mBuffer;
		mlIndexOffset = ring.mlOffset + lIndexOffset;
		mlRingFrame = mpGfx->GetDevice()->GetFrameCount();
		mlRingGeneration = mpGfx->GetRingGeneration();
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::DestroyStatic()
	{
		if(IsStatic() && mBuffer)
		{
			mpGfx->GetDevice()->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)mBuffer, mpAlloc);
		}
		if(IsStatic())
		{
			mBuffer = VK_NULL_HANDLE;
			mpAlloc = NULL;
		}
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::GetVertexInput(cVulkanVertexInput *apInput)
	{
		//Dynamic data is only valid in the ring for the frame it was written in
		if(IsStatic()==false)
		{
			mpGfx->GetCommandBuffer();	//Make sure the frame has started so the frame count is current
			if(	mlRingFrame != mpGfx->GetDevice()->GetFrameCount() || mlRingGeneration != mpGfx->GetRingGeneration() ||
				mBuffer == VK_NULL_HANDLE)
			{
				UploadToRing();
			}
		}

		for(size_t i=0; i<mvElementArrays.size(); ++i)
		{
			cVtxBufferGLElementArray *pElement = mvElementArrays[i];
			int lLocation = GetAttribLocation(pElement->mType);
			if(lLocation < 0) continue;

			VkFormat format = GetAttribFormat(pElement->mFormat, pElement->mlElementNum);
			if(format == VK_FORMAT_UNDEFINED) continue;

			unsigned int lStride = pElement->mlElementNum * GetVertexFormatByteSize(pElement->mFormat);
			apInput->Set(lLocation, mBuffer, mvElementOffset[i], lStride, format);
		}
	}

	//-----------------------------------------------------------------------

}
