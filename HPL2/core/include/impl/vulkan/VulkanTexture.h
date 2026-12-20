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

#ifndef HPL_VULKAN_TEXTURE_H
#define HPL_VULKAN_TEXTURE_H

#include <vulkan/vulkan.h>

#include "graphics/Texture.h"
#include "impl/vulkan/VulkanShaderTranslator.h"

#include <map>
#include <vector>

namespace hpl {

	//-----------------------------------------

	class cLowLevelGraphicsVulkan;
	class cVulkanSamplerKey;

	//-----------------------------------------

	enum eVulkanPixelConvert
	{
		eVulkanPixelConvert_None,
		eVulkanPixelConvert_AddAlpha8,		//RGB/BGR 8 bit to 4 channels, alpha 255
		eVulkanPixelConvert_FloatToHalf,	//32 bit float data to 16 bit float, padded to the channel count of the format
		eVulkanPixelConvert_FloatPad,		//32 bit float data padded to 4 channels (alpha 1)
	};

	class cVulkanFormatInfo
	{
	public:
		VkFormat mFormat;
		VkComponentMapping mSwizzle;
		eVulkanPixelConvert mConvert;
		int mlSrcChannels;		//Channels in the engine data
		int mlDstBytes;			//Bytes per pixel in the image (0 for compressed)
		int mlBlockBytes;		//Bytes per 4x4 block for compressed formats
		bool mbDepth;
	};

	extern bool GetVulkanFormatInfo(ePixelFormat aFormat, cVulkanFormatInfo *apInfo);

	//-----------------------------------------

	typedef std::map<int, VkImageView> tVulkanImageViewMap;
	typedef tVulkanImageViewMap::iterator tVulkanImageViewMapIt;

	class cVulkanImage
	{
	public:
		cVulkanImage();

		VkImage mImage;
		void *mpAlloc;
		VkImageView mView;		//For sampling, with the swizzle of the format
		VkFormat mFormat;
		int mlMipLevels;
		int mlLayers;
		unsigned int mlId;
		tVulkanImageViewMap m_mapAttachmentViews;	//Key: mip*1024 + layer
	};

	//-----------------------------------------

	class cVulkanTexture : public iTexture
	{
	public:
		cVulkanTexture(const tString& asName, eTextureType aType, eTextureUsage aUsage, iLowLevelGraphics* apLowLevelGraphics);
		~cVulkanTexture();

		bool CreateFromBitmap(cBitmap* pBmp);
		bool CreateAnimFromBitmapVec(std::vector<cBitmap*> *avBitmaps);
		bool CreateCubeFromBitmapVec(std::vector<cBitmap*> *avBitmaps);
		bool CreateFromRawData(const cVector3l &avSize,ePixelFormat aPixelFormat, unsigned char *apData);

		void SetRawData(	int alLevel, const cVector3l& avOffset, const cVector3l& avSize,
							ePixelFormat aPixelFormat, void *apData);

		void SetFilter(eTextureFilter aFilter);
		void SetAnisotropyDegree(float afX);

		void SetWrapS(eTextureWrap aMode);
		void SetWrapT(eTextureWrap aMode);
		void SetWrapR(eTextureWrap aMode);
		void SetWrapSTR(eTextureWrap aMode);

		void SetCompareMode(eTextureCompareMode aMode);
		void SetCompareFunc(eTextureCompareFunc aFunc);

		void AutoGenerateMipmaps();

		void Update(float afTimeStep);

		bool HasAnimation();
		void NextFrame();
		void PrevFrame();
		float GetT();
		float GetTimeCount();
		void SetTimeCount(float afX);
		int GetCurrentLowlevelHandle();

		/// Vulkan specific ///////////

		/**
		 * The image to use now (animated textures have one per frame). NULL if there is no data.
		 */
		cVulkanImage* GetCurrentImage();
		cVulkanImage* GetImage(int alIdx){ return alIdx < (int)mvImages.size() ? &mvImages[alIdx] : NULL;}

		/**
		 * A view of one mip level and layer (cube face or 3D slice) with no swizzle, for rendering into.
		 */
		VkImageView GetAttachmentView(int alMipLevel, int alLayer);
		/**
		 * The view of a render target to use in a compute shader, NULL if it is not 32 bit RGBA.
		 */
		static VkImageView GetStorageView(iTexture *apTexture, VkFormat aFormat=VK_FORMAT_R8G8B8A8_UNORM);

		void GetSamplerKey(cVulkanSamplerKey *apKey);
		eVulkanSamplerType GetSamplerType();
		bool IsDepth(){ return mbDepth;}
		VkFormat GetVulkanFormat(){ return mvImages.empty() ? VK_FORMAT_UNDEFINED : mvImages[0].mFormat;}
		bool GetAverageColor(cColor &aColor);
		bool IsOpaqueAt(float afU, float afV);

	private:
		bool CreateFromBitmapToIndex(cBitmap* apBmp, int alIdx);
		/**
		 * Average color and alpha of the picture, what rays know about a texture.
		 */
		void SetupRayData(cBitmap *apBmp);
		bool CreateImage(int alIdx, const cVector3l& avSize, ePixelFormat aFormat, int alMipLevels);
		void DestroyImages();

		/**
		 * Uploads all levels and faces of image alIdx in one go. avData[face*levels + level].
		 */
		bool UploadImage(int alIdx, const std::vector<const unsigned char*>& avData, const std::vector<int>& avDataSize,
						 int alLevels, int alFaces, bool abGenerateMips);

		/**
		 * Fills every mip level from level 0 by blitting.
		 */
		void GenerateMipmaps(VkCommandBuffer aCmd, cVulkanImage& aImage);

		int GetMipCount(const cVector3l& avSize);
		void ConvertPixels(const cVulkanFormatInfo& aInfo, const unsigned char *apSrc, int alPixels, unsigned char *apDst);

		cLowLevelGraphicsVulkan *mpGfx;
		std::vector<cVulkanImage> mvImages;
		bool mbContainsData;
		bool mbDepth;
		bool mbHasAverageColor;
		float mvAverageColor[3];
		std::vector<unsigned char> mvAlphaMap;	//Small copy of the alpha, empty if all of it is opaque
		int mlAlphaMapWidth;
		int mlAlphaMapHeight;

		float mfTimeCount;
		float mfTimeDir;
	};

};
#endif // HPL_VULKAN_TEXTURE_H
