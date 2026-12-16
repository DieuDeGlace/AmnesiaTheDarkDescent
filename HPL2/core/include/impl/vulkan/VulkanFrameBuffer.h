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

#ifndef HPL_VULKAN_FRAME_BUFFER_H
#define HPL_VULKAN_FRAME_BUFFER_H

#include <vulkan/vulkan.h>

#include "graphics/FrameBuffer.h"

namespace hpl {

	//-----------------------------------------

	class cLowLevelGraphicsVulkan;
	class cVulkanTexture;

	//-----------------------------------------

	class cVulkanDepthStencilBuffer : public iDepthStencilBuffer
	{
	public:
		cVulkanDepthStencilBuffer(cLowLevelGraphicsVulkan *apGfx, const cVector2l& avSize, int alDepthBits, int alStencilBits);
		~cVulkanDepthStencilBuffer();

		VkImage GetImage(){ return mImage;}
		VkImageView GetView(){ return mView;}
		VkFormat GetFormat(){ return mFormat;}
		bool HasDepth(){ return mbHasDepth;}
		bool HasStencil(){ return mbHasStencil;}

	private:
		cLowLevelGraphicsVulkan *mpGfx;
		VkImage mImage;
		void *mpAlloc;
		VkImageView mView;
		VkFormat mFormat;
		bool mbHasDepth;
		bool mbHasStencil;
	};

	//-----------------------------------------

	class cVulkanAttachment
	{
	public:
		cVulkanAttachment() : mpTexture(NULL), mpBuffer(NULL), mlMipLevel(0), mlLayer(0) {}

		bool IsSet(){ return mpTexture != NULL || mpBuffer != NULL;}
		void Clear(){ mpTexture = NULL; mpBuffer = NULL; mlMipLevel = 0; mlLayer = 0;}

		VkImageView GetView();
		VkFormat GetFormat();

		cVulkanTexture *mpTexture;
		cVulkanDepthStencilBuffer *mpBuffer;
		int mlMipLevel;
		int mlLayer;
	};

	//-----------------------------------------

	class cVulkanFrameBuffer : public iFrameBuffer
	{
	public:
		cVulkanFrameBuffer(const tString& asName, cLowLevelGraphicsVulkan *apGfx);
		~cVulkanFrameBuffer();

		void SetTexture2D(int alColorIdx, iTexture *apTexture, int alMipmapLevel=0);
		void SetTexture3D(int alColorIdx, iTexture *apTexture, int alZ, int alMipmapLevel=0);
		void SetTextureCubeMap(int alColorIdx, iTexture *apTexture, int alFace, int alMipmapLevel=0);

		void SetDepthTexture2D(iTexture *apTexture, int alMipmapLevel=0);
		void SetDepthTextureCubeMap(iTexture *apTexture, int alFace, int alMipmapLevel=0);

		void SetDepthStencilBuffer(iDepthStencilBuffer* apBuffer);

		bool CompileAndValidate();

		void PostBindUpdate();

		/// Vulkan specific ///////////

		/**
		 * Same as glDrawBuffers on this frame buffer.
		 */
		void SetDrawTargets(int *apTargets, int alNum);

		/**
		 * Views and formats of the color targets to render to, in draw target order. A NULL view means writes are dropped.
		 */
		int GetColorTargets(VkImageView *apViews, VkFormat *apFormats);
		VkImageView GetDepthView(){ return mDepth.GetView();}
		VkFormat GetDepthFormat(){ return mDepth.IsSet() ? mDepth.GetFormat() : VK_FORMAT_UNDEFINED;}
		VkImageView GetStencilView();
		VkFormat GetStencilFormat();

		/**
		 * Color target view of the first draw target (for copies from the frame buffer), NULL if none.
		 */
		cVulkanAttachment* GetReadAttachment();

		/**
		 * Smallest size of the attachments, rendering can not go outside it.
		 */
		cVector2l GetAttachmentMinSize();

		void OnTextureDestroyed(cVulkanTexture *apTexture);
		void OnDepthStencilBufferDestroyed(cVulkanDepthStencilBuffer *apBuffer);

	private:
		void SetColor(int alIdx, iTexture *apTexture, int alMip, int alLayer, eTextureType aType1, eTextureType aType2);
		void SetDepth(iTexture *apTexture, int alMip, int alLayer, eTextureType aType1, eTextureType aType2);
		void SetFirstSize(const cVector2l &avSize);

		cLowLevelGraphicsVulkan *mpGfx;

		cVulkanAttachment mvColor[kMaxDrawColorBuffers];
		cVulkanAttachment mDepth;
		cVulkanAttachment mStencil;

		int mvDrawTargets[kMaxDrawColorBuffers];
		int mlDrawTargetNum;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_FRAME_BUFFER_H
