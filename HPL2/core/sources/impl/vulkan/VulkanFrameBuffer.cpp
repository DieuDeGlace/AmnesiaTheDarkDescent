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

#include "impl/vulkan/VulkanFrameBuffer.h"
#include "impl/vulkan/VulkanTexture.h"
#include "impl/vulkan/LowLevelGraphicsVulkan.h"

#include "system/LowLevelSystem.h"

#include <vma/vk_mem_alloc.h>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// DEPTH AND STENCIL BUFFER
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static bool FormatHasStencil(VkFormat aFormat)
	{
		return	aFormat == VK_FORMAT_D32_SFLOAT_S8_UINT || aFormat == VK_FORMAT_D24_UNORM_S8_UINT ||
				aFormat == VK_FORMAT_D16_UNORM_S8_UINT || aFormat == VK_FORMAT_S8_UINT;
	}

	static bool FormatHasDepth(VkFormat aFormat)
	{
		return aFormat != VK_FORMAT_S8_UINT && aFormat != VK_FORMAT_UNDEFINED;
	}

	//-----------------------------------------------------------------------

	cVulkanDepthStencilBuffer::cVulkanDepthStencilBuffer(cLowLevelGraphicsVulkan *apGfx, const cVector2l& avSize, int alDepthBits, int alStencilBits)
		: iDepthStencilBuffer(avSize,alDepthBits,alStencilBits)
	{
		mpGfx = apGfx;
		mImage = VK_NULL_HANDLE;
		mpAlloc = NULL;
		mView = VK_NULL_HANDLE;
		mFormat = VK_FORMAT_UNDEFINED;
		mbHasDepth = false;
		mbHasStencil = false;

		if(alDepthBits>0 && alStencilBits>0)
		{
			if(alDepthBits != 24 || alStencilBits != 8)
			{
				Error("Depth-stencil has %d depth bits and %d stencil bits! Only a combination of 24 depth bits and 8 stencil bits is supported!\n",
						mlDepthBits, mlStencilBits);
				return;
			}
			mFormat = mpGfx->GetDepthStencilFormat();
		}
		else if(alDepthBits > 0)
		{
			if(alDepthBits != 16 && alDepthBits != 24 && alDepthBits != 32)
			{
				Error("Invalid depth format: %d bits! Could not create depth buffer\n",alDepthBits);
				return;
			}
			mFormat = mpGfx->GetDepthFormat(alDepthBits);
		}
		else if(alStencilBits > 0)
		{
			//Stencil only formats are not always there, the packed format works everywhere
			VkFormatProperties props;
			vkGetPhysicalDeviceFormatProperties(mpGfx->GetDevice()->GetPhysicalDevice(), VK_FORMAT_S8_UINT, &props);
			if(props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
				mFormat = VK_FORMAT_S8_UINT;
			else
				mFormat = mpGfx->GetDepthStencilFormat();
		}
		else
		{
			return;
		}

		mbHasDepth = alDepthBits > 0;
		mbHasStencil = alStencilBits > 0;

		cVulkanDevice *pDevice = mpGfx->GetDevice();

		VkImageCreateInfo imageInfo = {};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.format = mFormat;
		imageInfo.extent.width = avSize.x;
		imageInfo.extent.height = avSize.y;
		imageInfo.extent.depth = 1;
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VmaAllocationCreateInfo allocInfo = {};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		VmaAllocation alloc = NULL;
		if(vmaCreateImage(pDevice->GetAllocator(), &imageInfo, &allocInfo, &mImage, &alloc, NULL) != VK_SUCCESS)
		{
			Error("Could not create depth stencil buffer %dx%d\n", avSize.x, avSize.y);
			mImage = VK_NULL_HANDLE;
			return;
		}
		mpAlloc = alloc;

		VkImageAspectFlags aspect = 0;
		if(FormatHasDepth(mFormat)) aspect |= VK_IMAGE_ASPECT_DEPTH_BIT;
		if(FormatHasStencil(mFormat)) aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;

		VkImageViewCreateInfo viewInfo = {};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = mImage;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = mFormat;
		viewInfo.subresourceRange.aspectMask = aspect;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.layerCount = 1;
		vkCreateImageView(pDevice->GetDevice(), &viewInfo, NULL, &mView);

		//To the general layout, cleared
		VkCommandBuffer cmd = pDevice->BeginSingleTimeCommands();
		cVulkanDevice::TransitionImage(cmd, mImage, aspect, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
										VK_PIPELINE_STAGE_2_NONE, 0,
										VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
		VkClearDepthStencilValue clear = { 1.0f, 0 };
		VkImageSubresourceRange range = viewInfo.subresourceRange;
		vkCmdClearDepthStencilImage(cmd, mImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
		cVulkanDevice::TransitionImage(cmd, mImage, aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
										VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
										VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
		pDevice->EndSingleTimeCommands(cmd);
	}

	//-----------------------------------------------------------------------

	cVulkanDepthStencilBuffer::~cVulkanDepthStencilBuffer()
	{
		mpGfx->OnDepthStencilBufferDestroyed(this);
		mpGfx->GetDevice()->DeferDelete(eVulkanDeferredType_ImageView, (unsigned long long)mView);
		mpGfx->GetDevice()->DeferDelete(eVulkanDeferredType_Image, (unsigned long long)mImage, mpAlloc);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// ATTACHMENT
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	VkImageView cVulkanAttachment::GetView()
	{
		if(mpTexture) return mpTexture->GetAttachmentView(mlMipLevel, mlLayer);
		if(mpBuffer) return mpBuffer->GetView();
		return VK_NULL_HANDLE;
	}

	VkFormat cVulkanAttachment::GetFormat()
	{
		if(mpTexture) return mpTexture->GetVulkanFormat();
		if(mpBuffer) return mpBuffer->GetFormat();
		return VK_FORMAT_UNDEFINED;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// FRAME BUFFER
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanFrameBuffer::cVulkanFrameBuffer(const tString& asName, cLowLevelGraphicsVulkan *apGfx) : iFrameBuffer(asName, apGfx)
	{
		mpGfx = apGfx;
		mlDrawTargetNum = 0;
		for(int i=0; i<kMaxDrawColorBuffers; ++i) mvDrawTargets[i] = i;
	}

	cVulkanFrameBuffer::~cVulkanFrameBuffer()
	{
		mpGfx->OnFrameBufferDestroyed(this);
	}

	//-----------------------------------------------------------------------

	void cVulkanFrameBuffer::SetColor(int alIdx, iTexture *apTexture, int alMip, int alLayer, eTextureType aType1, eTextureType aType2)
	{
		if(alIdx < 0 || alIdx >= kMaxDrawColorBuffers) return;

		//Like OpenGL, NULL removes the attachment but the color buffer pointer is kept
		if(apTexture == NULL)
		{
			mvColor[alIdx].Clear();
			return;
		}
		if(apTexture->GetType() != aType1 && apTexture->GetType() != aType2) return;

		mvColor[alIdx].Clear();
		mvColor[alIdx].mpTexture = static_cast<cVulkanTexture*>(apTexture);
		mvColor[alIdx].mlMipLevel = alMip;
		mvColor[alIdx].mlLayer = alLayer;
		mpColorBuffer[alIdx] = apTexture;

		SetFirstSize(cVector2l(apTexture->GetSize().x,apTexture->GetSize().y));
	}

	void cVulkanFrameBuffer::SetDepth(iTexture *apTexture, int alMip, int alLayer, eTextureType aType1, eTextureType aType2)
	{
		if(apTexture == NULL)
		{
			mDepth.Clear();
			return;
		}
		if(apTexture->GetType() != aType1 && apTexture->GetType() != aType2) return;

		mDepth.Clear();
		mDepth.mpTexture = static_cast<cVulkanTexture*>(apTexture);
		mDepth.mlMipLevel = alMip;
		mDepth.mlLayer = alLayer;
		mpDepthBuffer = apTexture;

		SetFirstSize(cVector2l(apTexture->GetSize().x,apTexture->GetSize().y));
	}

	//-----------------------------------------------------------------------

	void cVulkanFrameBuffer::SetTexture2D(int alColorIdx, iTexture *apTexture, int alMipmapLevel)
	{
		SetColor(alColorIdx, apTexture, alMipmapLevel, 0, eTextureType_2D, eTextureType_Rect);
	}

	void cVulkanFrameBuffer::SetTexture3D(int alColorIdx, iTexture *apTexture, int alZ, int alMipmapLevel)
	{
		SetColor(alColorIdx, apTexture, alMipmapLevel, alZ, eTextureType_3D, eTextureType_3D);
	}

	void cVulkanFrameBuffer::SetTextureCubeMap(int alColorIdx, iTexture *apTexture, int alFace, int alMipmapLevel)
	{
		SetColor(alColorIdx, apTexture, alMipmapLevel, alFace, eTextureType_CubeMap, eTextureType_CubeMap);
	}

	void cVulkanFrameBuffer::SetDepthTexture2D(iTexture *apTexture, int alMipmapLevel)
	{
		SetDepth(apTexture, alMipmapLevel, 0, eTextureType_2D, eTextureType_Rect);
	}

	void cVulkanFrameBuffer::SetDepthTextureCubeMap(iTexture *apTexture, int alFace, int alMipmapLevel)
	{
		SetDepth(apTexture, alMipmapLevel, alFace, eTextureType_CubeMap, eTextureType_CubeMap);
	}

	//-----------------------------------------------------------------------

	void cVulkanFrameBuffer::SetDepthStencilBuffer(iDepthStencilBuffer* apBuffer)
	{
		if(apBuffer == NULL)
		{
			mDepth.Clear();
			mStencil.Clear();
			return;
		}

		cVulkanDepthStencilBuffer *pBuffer = static_cast<cVulkanDepthStencilBuffer*>(apBuffer);
		if(pBuffer->GetDepthBits() > 0)
		{
			mDepth.Clear();
			mDepth.mpBuffer = pBuffer;
			mpDepthBuffer = apBuffer;
		}
		if(pBuffer->GetStencilBits() > 0)
		{
			mStencil.Clear();
			mStencil.mpBuffer = pBuffer;
			mpStencilBuffer = apBuffer;
		}

		SetFirstSize(apBuffer->GetSize());
	}

	//-----------------------------------------------------------------------

	bool cVulkanFrameBuffer::CompileAndValidate()
	{
		//Draw to all color buffers, in order
		mlDrawTargetNum = 0;
		for(int i=0; i<kMaxDrawColorBuffers; ++i)
		{
			if(mpColorBuffer[i] != NULL) mvDrawTargets[mlDrawTargetNum++] = i;
		}

		bool bRet = true;
		for(int i=0; i<kMaxDrawColorBuffers; ++i)
		{
			if(mvColor[i].mpTexture && mvColor[i].mpTexture->GetVulkanFormat() == VK_FORMAT_UNDEFINED)
			{
				Error("Frame buffer '%s' is not complete! Incomplete attachments!\n", msName.c_str());
				bRet = false;
			}
		}
		if(mlDrawTargetNum == 0 && mDepth.IsSet()==false && mStencil.IsSet()==false)
		{
			Error("Frame buffer '%s' is not complete! Missing attachments!\n", msName.c_str());
			bRet = false;
		}

		//Vulkan needs depth and stencil to be the same image
		if(mDepth.IsSet() && mStencil.IsSet() && (mDepth.mpBuffer != mStencil.mpBuffer || mDepth.mpTexture != NULL))
		{
			Warning("Frame buffer '%s' has separate depth and stencil attachments, stencil is not used\n", msName.c_str());
		}

		return bRet;
	}

	//-----------------------------------------------------------------------

	void cVulkanFrameBuffer::PostBindUpdate()
	{
		for(int i=0; i<kMaxDrawColorBuffers; ++i)
		{
			if(mvColor[i].mpTexture && mvColor[i].mpTexture->UsesMipMaps())
				mvColor[i].mpTexture->AutoGenerateMipmaps();
		}
		if(mDepth.mpTexture && mDepth.mpTexture->UsesMipMaps())
			mDepth.mpTexture->AutoGenerateMipmaps();
	}

	//-----------------------------------------------------------------------

	void cVulkanFrameBuffer::SetDrawTargets(int *apTargets, int alNum)
	{
		if(alNum > kMaxDrawColorBuffers) alNum = kMaxDrawColorBuffers;
		mlDrawTargetNum = alNum;
		for(int i=0; i<alNum; ++i) mvDrawTargets[i] = apTargets[i];
	}

	//-----------------------------------------------------------------------

	int cVulkanFrameBuffer::GetColorTargets(VkImageView *apViews, VkFormat *apFormats)
	{
		for(int i=0; i<mlDrawTargetNum; ++i)
		{
			int lIdx = mvDrawTargets[i];
			if(lIdx >= 0 && lIdx < kMaxDrawColorBuffers && mvColor[lIdx].IsSet())
			{
				apViews[i] = mvColor[lIdx].GetView();
				apFormats[i] = mvColor[lIdx].GetFormat();
			}
			else
			{
				apViews[i] = VK_NULL_HANDLE;
				apFormats[i] = VK_FORMAT_UNDEFINED;
			}
		}
		return mlDrawTargetNum;
	}

	//-----------------------------------------------------------------------

	VkImageView cVulkanFrameBuffer::GetStencilView()
	{
		if(mStencil.IsSet()==false) return VK_NULL_HANDLE;
		//Only usable when it is the same image as the depth (or there is no depth)
		if(mDepth.IsSet() && (mDepth.mpTexture != NULL || mDepth.mpBuffer != mStencil.mpBuffer)) return VK_NULL_HANDLE;
		return mStencil.GetView();
	}

	VkFormat cVulkanFrameBuffer::GetStencilFormat()
	{
		if(GetStencilView() == VK_NULL_HANDLE) return VK_FORMAT_UNDEFINED;
		return mStencil.GetFormat();
	}

	//-----------------------------------------------------------------------

	cVulkanAttachment* cVulkanFrameBuffer::GetReadAttachment()
	{
		//OpenGL reads from the first draw buffer
		for(int i=0; i<mlDrawTargetNum; ++i)
		{
			int lIdx = mvDrawTargets[i];
			if(lIdx >= 0 && lIdx < kMaxDrawColorBuffers && mvColor[lIdx].mpTexture) return &mvColor[lIdx];
			break;
		}
		return NULL;
	}

	//-----------------------------------------------------------------------

	static void MinSize(cVector2l& avSize, const cVector2l& avX)
	{
		if(avSize.x < 0 || avX.x < avSize.x) avSize.x = avX.x;
		if(avSize.y < 0 || avX.y < avSize.y) avSize.y = avX.y;
	}

	static cVector2l GetAttachmentSize(cVulkanAttachment& aAttachment)
	{
		if(aAttachment.mpBuffer) return aAttachment.mpBuffer->GetSize();
		cVector2l vSize(aAttachment.mpTexture->GetSize().x >> aAttachment.mlMipLevel, aAttachment.mpTexture->GetSize().y >> aAttachment.mlMipLevel);
		if(vSize.x < 1) vSize.x = 1;
		if(vSize.y < 1) vSize.y = 1;
		return vSize;
	}

	cVector2l cVulkanFrameBuffer::GetAttachmentMinSize()
	{
		cVector2l vSize(-1,-1);
		for(int i=0; i<mlDrawTargetNum; ++i)
		{
			int lIdx = mvDrawTargets[i];
			if(lIdx >= 0 && lIdx < kMaxDrawColorBuffers && mvColor[lIdx].IsSet()) MinSize(vSize, GetAttachmentSize(mvColor[lIdx]));
		}
		if(mDepth.IsSet()) MinSize(vSize, GetAttachmentSize(mDepth));
		if(GetStencilView() != VK_NULL_HANDLE) MinSize(vSize, GetAttachmentSize(mStencil));
		if(vSize.x < 0) vSize = mvSize;
		return vSize;
	}

	//-----------------------------------------------------------------------

	void cVulkanFrameBuffer::OnTextureDestroyed(cVulkanTexture *apTexture)
	{
		for(int i=0; i<kMaxDrawColorBuffers; ++i)
		{
			if(mvColor[i].mpTexture == apTexture) mvColor[i].Clear();
			if(mpColorBuffer[i] == apTexture) mpColorBuffer[i] = NULL;
		}
		if(mDepth.mpTexture == apTexture) mDepth.Clear();
		if(mpDepthBuffer == apTexture) mpDepthBuffer = NULL;
	}

	void cVulkanFrameBuffer::OnDepthStencilBufferDestroyed(cVulkanDepthStencilBuffer *apBuffer)
	{
		if(mDepth.mpBuffer == apBuffer) mDepth.Clear();
		if(mStencil.mpBuffer == apBuffer) mStencil.Clear();
		if(mpDepthBuffer == apBuffer) mpDepthBuffer = NULL;
		if(mpStencilBuffer == apBuffer) mpStencilBuffer = NULL;
	}

	//-----------------------------------------------------------------------

	void cVulkanFrameBuffer::SetFirstSize(const cVector2l &avSize)
	{
		if(mvSize.x > -1) return;
		mvSize = avSize;
	}

	//-----------------------------------------------------------------------

}
