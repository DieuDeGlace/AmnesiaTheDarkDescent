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
#include "math/Math.h"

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
		mlBaseOffset = 0;
		mlIndexOffset = 0;
		mlRingGeneration = 0;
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

		if(aTypes & eVertexElementFlag_Position) ++mlPositionUpdateCount;

		if(IsStatic())
		{
			//A new buffer, draws already recorded keep the old one until the GPU is done
			UploadStatic();
		}
		else
		{
			//Written to the ring when drawn
			mlRingGeneration = 0;
		}
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::Draw(eVertexBufferDrawType aDrawType)
	{
		if(mbCompiled==false) return;

		eVertexBufferDrawType drawType = aDrawType == eVertexBufferDrawType_LastEnum ? mDrawType : aDrawType;
		int lCount = GetIndexNum();
		if(mlElementNum >= 0) lCount = cMath::Min(lCount, mlElementNum);
		if(lCount <= 0) return;

		//Quads and line loops have no Vulkan topology, their indices are rebuilt
		if(drawType == eVertexBufferDrawType_Quad || drawType == eVertexBufferDrawType_LineLoop)
		{
			DrawIndices(&mvIndexArray[0], lCount, drawType);
			return;
		}

		cVulkanVertexInput input;
		GetVertexInput(&input);

		mpGfx->Draw(input, drawType, mBuffer, mlBaseOffset + mlIndexOffset, (unsigned int)lCount);
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::DrawIndices(unsigned int *apIndices, int alCount, eVertexBufferDrawType aDrawType)
	{
		if(mbCompiled==false || alCount <= 0) return;

		eVertexBufferDrawType drawType = aDrawType == eVertexBufferDrawType_LastEnum ? mDrawType : aDrawType;

		cVulkanVertexInput input;
		GetVertexInput(&input);

		int lIndexNum;
		cVulkanRingAlloc indices = mpGfx->AllocIndices(apIndices, alCount, &drawType, &lIndexNum);

		mpGfx->Draw(input, drawType, indices.mBuffer, indices.mlOffset, (unsigned int)lIndexNum);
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

	iVertexBuffer* cVulkanVertexBuffer::CreateCopy(	eVertexBufferType aType, eVertexBufferUsageType aUsageType,
													tVertexElementFlag alVtxToCopy)
	{
		if(alVtxToCopy == eFlagBit_All) alVtxToCopy = mVertexFlags;

		int lVertexNum = GetVertexNum();
		int lIndexNum = GetIndexNum();
		cVulkanVertexBuffer *pVtxBuff = hplNew(cVulkanVertexBuffer, (mpGfx, aType, mDrawType, aUsageType, lVertexNum, lIndexNum));

		//Copy the vertices to the new buffer.
		for(size_t i=0; i<mvElementArrays.size(); ++i)
		{
			cVtxBufferGLElementArray *pSrcElement = mvElementArrays[i];
			if( (pSrcElement->mFlag & alVtxToCopy) == 0) continue;

			pVtxBuff->CreateElementArray(pSrcElement->mType,pSrcElement->mFormat,pSrcElement->mlElementNum,pSrcElement->mlProgramVarIndex);
			cVtxBufferGLElementArray *pDestElement = pVtxBuff->GetElementArray(pSrcElement->mType);

			pDestElement->Resize(pSrcElement->Size());

			memcpy(	pDestElement->GetArrayPtr(), pSrcElement->GetArrayPtr(),
					pSrcElement->Size() * GetVertexFormatByteSize(pSrcElement->mFormat));
		}

		//Copy indices to the new buffer
		pVtxBuff->ResizeIndices(lIndexNum);
		if(lIndexNum > 0) memcpy(pVtxBuff->GetIndices(), GetIndices(), lIndexNum * sizeof(unsigned int));

		pVtxBuff->mbTangents = mbTangents;
		pVtxBuff->mbHasShadowDouble = mbHasShadowDouble;

		pVtxBuff->Compile(0);

		return pVtxBuff;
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
		else mlRingGeneration = 0;
	}

	//-----------------------------------------------------------------------

	iVertexBufferOpenGL* cVulkanVertexBuffer::CreateDataCopy(	tVertexElementFlag aFlags, eVertexBufferDrawType aDrawType,
																eVertexBufferUsageType aUsageType,
																int alReserveVtxSize,int alReserveIdxSize)
	{
		return hplNew(cVulkanVertexBuffer, (mpGfx, mType, aDrawType, aUsageType, alReserveVtxSize, alReserveIdxSize));
	}

	//-----------------------------------------------------------------------

	VkDeviceSize cVulkanVertexBuffer::UpdateLayout()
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
		mlIndexOffset = lSize;
		lSize += (VkDeviceSize)mvIndexArray.size() * sizeof(unsigned int);

		return lSize > 0 ? lSize : 16;
	}

	void cVulkanVertexBuffer::CopyData(void *apDest)
	{
		unsigned char *pDest = (unsigned char*)apDest;
		for(size_t i=0; i<mvElementArrays.size(); ++i)
		{
			cVtxBufferGLElementArray *pElement = mvElementArrays[i];
			size_t lBytes = pElement->Size() * GetVertexFormatByteSize(pElement->mFormat);
			if(lBytes) memcpy(pDest + mvElementOffset[i], pElement->GetArrayPtr(), lBytes);
		}
		if(mvIndexArray.empty()==false)
		{
			memcpy(pDest + mlIndexOffset, &mvIndexArray[0], mvIndexArray.size()*sizeof(unsigned int));
		}
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::UploadStatic()
	{
		DestroyStatic();

		void *pData;
		VkBufferUsageFlags usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
		if(mpGfx->GetDevice()->CreateMappedBuffer(UpdateLayout(), usage, false, &mBuffer, &mpAlloc, &pData)==false) return;

		CopyData(pData);
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::UploadToRing()
	{
		cVulkanRingAlloc ring = mpGfx->AllocRing(UpdateLayout(), 16);
		CopyData(ring.mpData);

		mBuffer = ring.mBuffer;
		mlBaseOffset = ring.mlOffset;
		mlRingGeneration = mpGfx->GetRingGeneration();
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::DestroyStatic()
	{
		if(IsStatic()==false) return;	//The ring is not owned by this buffer

		if(mBuffer) mpGfx->GetDevice()->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)mBuffer, mpAlloc);
		mBuffer = VK_NULL_HANDLE;
		mpAlloc = NULL;
	}

	//-----------------------------------------------------------------------

	void cVulkanVertexBuffer::GetVertexInput(cVulkanVertexInput *apInput)
	{
		//Dynamic data is only valid in the ring for the frame it was written in
		if(IsStatic()==false)
		{
			mpGfx->GetCommandBuffer();	//Make sure the frame has started so the generation is current
			if(mlRingGeneration != mpGfx->GetRingGeneration()) UploadToRing();
		}

		for(size_t i=0; i<mvElementArrays.size(); ++i)
		{
			cVtxBufferGLElementArray *pElement = mvElementArrays[i];
			int lLocation = GetAttribLocation(pElement->mType);
			if(lLocation < 0) continue;

			VkFormat format = GetAttribFormat(pElement->mFormat, pElement->mlElementNum);
			if(format == VK_FORMAT_UNDEFINED) continue;

			unsigned int lStride = pElement->mlElementNum * GetVertexFormatByteSize(pElement->mFormat);
			apInput->Set(lLocation, mBuffer, mlBaseOffset + mvElementOffset[i], lStride, format);
		}
	}

	//-----------------------------------------------------------------------

}
