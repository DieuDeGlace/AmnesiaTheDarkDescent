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

#include "impl/vulkan/VulkanTexture.h"
#include "impl/vulkan/LowLevelGraphicsVulkan.h"

#include "system/LowLevelSystem.h"
#include "math/Math.h"
#include "graphics/Bitmap.h"

#include <vma/vk_mem_alloc.h>

#include <cmath>
#include <cstring>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// FORMATS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static VkComponentMapping MakeSwizzle(VkComponentSwizzle r, VkComponentSwizzle g, VkComponentSwizzle b, VkComponentSwizzle a)
	{
		VkComponentMapping mapping = { r, g, b, a };
		return mapping;
	}

	static const VkComponentSwizzle kR = VK_COMPONENT_SWIZZLE_R;
	static const VkComponentSwizzle kG = VK_COMPONENT_SWIZZLE_G;
	static const VkComponentSwizzle kB = VK_COMPONENT_SWIZZLE_B;
	static const VkComponentSwizzle kA = VK_COMPONENT_SWIZZLE_A;
	static const VkComponentSwizzle k0 = VK_COMPONENT_SWIZZLE_ZERO;
	static const VkComponentSwizzle k1 = VK_COMPONENT_SWIZZLE_ONE;

	bool GetVulkanFormatInfo(ePixelFormat aFormat, cVulkanFormatInfo *apInfo)
	{
		cVulkanFormatInfo& info = *apInfo;
		info.mSwizzle = MakeSwizzle(kR,kG,kB,kA);
		info.mConvert = eVulkanPixelConvert_None;
		info.mlSrcChannels = GetChannelsInPixelFormat(aFormat);
		info.mlBlockBytes = 0;
		info.mbDepth = false;

		switch(aFormat)
		{
		//The old single channel formats read like OpenGL: alpha is (0,0,0,a), luminance is (l,l,l,1)
		case ePixelFormat_Alpha:			info.mFormat = VK_FORMAT_R8_UNORM; info.mlDstBytes = 1; info.mSwizzle = MakeSwizzle(k0,k0,k0,kR); break;
		case ePixelFormat_Luminance:		info.mFormat = VK_FORMAT_R8_UNORM; info.mlDstBytes = 1; info.mSwizzle = MakeSwizzle(kR,kR,kR,k1); break;
		case ePixelFormat_LuminanceAlpha:	info.mFormat = VK_FORMAT_R8G8_UNORM; info.mlDstBytes = 2; info.mSwizzle = MakeSwizzle(kR,kR,kR,kG); break;
		case ePixelFormat_RGB:				info.mFormat = VK_FORMAT_R8G8B8A8_UNORM; info.mlDstBytes = 4; info.mConvert = eVulkanPixelConvert_AddAlpha8; info.mSwizzle = MakeSwizzle(kR,kG,kB,k1); break;
		case ePixelFormat_RGBA:				info.mFormat = VK_FORMAT_R8G8B8A8_UNORM; info.mlDstBytes = 4; break;
		case ePixelFormat_BGR:				info.mFormat = VK_FORMAT_B8G8R8A8_UNORM; info.mlDstBytes = 4; info.mConvert = eVulkanPixelConvert_AddAlpha8; info.mSwizzle = MakeSwizzle(kR,kG,kB,k1); break;
		case ePixelFormat_BGRA:				info.mFormat = VK_FORMAT_B8G8R8A8_UNORM; info.mlDstBytes = 4; break;

		case ePixelFormat_DXT1:				info.mFormat = VK_FORMAT_BC1_RGBA_UNORM_BLOCK; info.mlDstBytes = 0; info.mlBlockBytes = 8; break;
		case ePixelFormat_DXT3:				info.mFormat = VK_FORMAT_BC2_UNORM_BLOCK; info.mlDstBytes = 0; info.mlBlockBytes = 16; break;
		case ePixelFormat_DXT5:				info.mFormat = VK_FORMAT_BC3_UNORM_BLOCK; info.mlDstBytes = 0; info.mlBlockBytes = 16; break;

		case ePixelFormat_Depth16:			info.mFormat = VK_FORMAT_D16_UNORM; info.mlDstBytes = 2; info.mbDepth = true; break;
		case ePixelFormat_Depth24:
		case ePixelFormat_Depth32:			info.mFormat = VK_FORMAT_D32_SFLOAT; info.mlDstBytes = 4; info.mbDepth = true; break;

		//Float formats, the engine gives 32 bit float data for these (like OpenGL with GL_FLOAT)
		case ePixelFormat_Alpha16:			info.mFormat = VK_FORMAT_R16_SFLOAT; info.mlDstBytes = 2; info.mConvert = eVulkanPixelConvert_FloatToHalf; info.mSwizzle = MakeSwizzle(k0,k0,k0,kR); break;
		case ePixelFormat_Luminance16:		info.mFormat = VK_FORMAT_R16_SFLOAT; info.mlDstBytes = 2; info.mConvert = eVulkanPixelConvert_FloatToHalf; info.mSwizzle = MakeSwizzle(kR,kR,kR,k1); break;
		case ePixelFormat_LuminanceAlpha16:	info.mFormat = VK_FORMAT_R16G16_SFLOAT; info.mlDstBytes = 4; info.mConvert = eVulkanPixelConvert_FloatToHalf; info.mSwizzle = MakeSwizzle(kR,kR,kR,kG); break;
		case ePixelFormat_RGB16:			info.mFormat = VK_FORMAT_R16G16B16A16_SFLOAT; info.mlDstBytes = 8; info.mConvert = eVulkanPixelConvert_FloatToHalf; info.mSwizzle = MakeSwizzle(kR,kG,kB,k1); break;
		case ePixelFormat_RGBA16:			info.mFormat = VK_FORMAT_R16G16B16A16_SFLOAT; info.mlDstBytes = 8; info.mConvert = eVulkanPixelConvert_FloatToHalf; break;
		case ePixelFormat_Alpha32:			info.mFormat = VK_FORMAT_R32_SFLOAT; info.mlDstBytes = 4; info.mSwizzle = MakeSwizzle(k0,k0,k0,kR); break;
		case ePixelFormat_Luminance32:		info.mFormat = VK_FORMAT_R32_SFLOAT; info.mlDstBytes = 4; info.mSwizzle = MakeSwizzle(kR,kR,kR,k1); break;
		case ePixelFormat_LuminanceAlpha32:	info.mFormat = VK_FORMAT_R32G32_SFLOAT; info.mlDstBytes = 8; info.mSwizzle = MakeSwizzle(kR,kR,kR,kG); break;
		case ePixelFormat_RGB32:			info.mFormat = VK_FORMAT_R32G32B32A32_SFLOAT; info.mlDstBytes = 16; info.mConvert = eVulkanPixelConvert_FloatPad; info.mSwizzle = MakeSwizzle(kR,kG,kB,k1); break;
		case ePixelFormat_RGBA32:			info.mFormat = VK_FORMAT_R32G32B32A32_SFLOAT; info.mlDstBytes = 16; break;

		default:
			return false;
		}
		return true;
	}

	//-----------------------------------------------------------------------

	static unsigned short FloatToHalf(float afX)
	{
		unsigned int lBits;
		memcpy(&lBits, &afX, 4);

		unsigned int lSign = (lBits >> 16) & 0x8000;
		int lExp = (int)((lBits >> 23) & 0xFF) - 127 + 15;
		unsigned int lMantissa = lBits & 0x7FFFFF;

		if(((lBits >> 23) & 0xFF) == 0xFF)	//Inf or NaN
			return (unsigned short)(lSign | 0x7C00 | (lMantissa ? 0x200 : 0));
		if(lExp >= 31) return (unsigned short)(lSign | 0x7C00);	//Too large, inf
		if(lExp <= 0)
		{
			if(lExp < -10) return (unsigned short)lSign;		//Too small, zero
			lMantissa |= 0x800000;
			unsigned int lShift = (unsigned int)(14 - lExp);
			unsigned int lHalf = lMantissa >> lShift;
			if((lMantissa >> (lShift-1)) & 1) ++lHalf;		//Round
			return (unsigned short)(lSign | lHalf);
		}
		unsigned int lHalf = lSign | ((unsigned int)lExp << 10) | (lMantissa >> 13);
		if(lMantissa & 0x1000) ++lHalf;	//Round, may carry into the exponent which is correct
		return (unsigned short)lHalf;
	}

	//-----------------------------------------------------------------------

	static unsigned int glNextImageId = 1;

	cVulkanImage::cVulkanImage()
	{
		mImage = VK_NULL_HANDLE;
		mpAlloc = NULL;
		mView = VK_NULL_HANDLE;
		mFormat = VK_FORMAT_UNDEFINED;
		mlMipLevels = 1;
		mlLayers = 1;
		mlId = 0;
	}

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanTexture::cVulkanTexture(const tString& asName, eTextureType aType, eTextureUsage aUsage, iLowLevelGraphics* apLowLevelGraphics)
		: iTexture(asName,_W(""),aType, aUsage, apLowLevelGraphics)
	{
		mpGfx = static_cast<cLowLevelGraphicsVulkan*>(apLowLevelGraphics);
		mbContainsData = false;
		mbDepth = false;
		mbHasAverageColor = false;
		mvAverageColor[0] = 0.5f;
		mvAverageColor[1] = 0.5f;
		mvAverageColor[2] = 0.5f;
		mfTimeCount = 0;
		mfTimeDir = 1;
	}

	//-----------------------------------------------------------------------

	bool cVulkanTexture::GetAverageColor(cColor &aColor)
	{
		if(mbHasAverageColor==false) return false;
		aColor = cColor(mvAverageColor[0], mvAverageColor[1], mvAverageColor[2], 1.0f);
		return true;
	}

	//-----------------------------------------------------------------------

	static bool ComputeBitmapAverageColor(cBitmap *apBmp, float afOut[3])
	{
		if(apBmp==NULL) return false;
		cBitmapData *pData = apBmp->GetData(0,0);
		if(pData==NULL || pData->mpData==NULL) return false;

		ePixelFormat format = apBmp->GetPixelFormat();
		int lBpp = 0;
		int lR = 0, lG = 1, lB = 2;
		if(format == ePixelFormat_RGB)			{ lBpp = 3; }
		else if(format == ePixelFormat_RGBA)	{ lBpp = 4; }
		else if(format == ePixelFormat_BGR)		{ lBpp = 3; lR = 2; lB = 0; }
		else if(format == ePixelFormat_BGRA)	{ lBpp = 4; lR = 2; lB = 0; }
		else return false;

		int lPixels = apBmp->GetWidth() * apBmp->GetHeight();
		if(lPixels <= 0) return false;
		int lStep = lPixels / 4096;
		if(lStep < 1) lStep = 1;

		double vSum[3] = { 0.0, 0.0, 0.0 };
		int lCount = 0;
		for(int i=0; i<lPixels; i+=lStep)
		{
			const unsigned char *pPix = pData->mpData + (size_t)i * (size_t)lBpp;
			if((size_t)(i * lBpp + lBpp) > (size_t)pData->mlSize) break;
			vSum[0] += pPix[lR] / 255.0;
			vSum[1] += pPix[lG] / 255.0;
			vSum[2] += pPix[lB] / 255.0;
			++lCount;
		}
		if(lCount <= 0) return false;

		afOut[0] = (float)(vSum[0] / (double)lCount);
		afOut[1] = (float)(vSum[1] / (double)lCount);
		afOut[2] = (float)(vSum[2] / (double)lCount);
		return true;
	}

	cVulkanTexture::~cVulkanTexture()
	{
		mpGfx->OnTextureDestroyed(this);
		DestroyImages();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanTexture::CreateFromBitmap(cBitmap* apBmp)
	{
		DestroyImages();
		mvImages.resize(1);
		return CreateFromBitmapToIndex(apBmp, 0);
	}

	//-----------------------------------------------------------------------

	bool cVulkanTexture::CreateAnimFromBitmapVec(std::vector<cBitmap*> *avBitmaps)
	{
		DestroyImages();
		mvImages.resize(avBitmaps->size());
		for(size_t i=0; i<avBitmaps->size(); ++i)
		{
			if(CreateFromBitmapToIndex((*avBitmaps)[i], (int)i)==false) return false;
		}
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanTexture::CreateCubeFromBitmapVec(std::vector<cBitmap*> *avBitmaps)
	{
		if(mUsage == eTextureUsage_RenderTarget || mType != eTextureType_CubeMap) return false;
		if(avBitmaps->size()<6)
		{
			Error("Only %d bitmaps supplied for creation of cube map, 6 needed.",avBitmaps->size());
			return false;
		}

		DestroyImages();
		mvImages.resize(1);

		//All faces have to be the same, use the first for the setup
		cBitmap *pFirst = (*avBitmaps)[0];
		mvSize = pFirst->GetSize();
		mPixelFormat = pFirst->GetPixelFormat();
		mbIsCompressed = PixelFormatIsCompressed(mPixelFormat);

		int lMips = pFirst->GetNumOfMipMaps();
		int lLevels = mbUseMipMaps ? lMips : 1;
		bool bGenerate = mbUseMipMaps && lMips <= 1 && mbIsCompressed==false;
		if(mbUseMipMaps && lMips <= 1 && mbIsCompressed) mbUseMipMaps = false;

		int lImageLevels = bGenerate ? GetMipCount(mvSize) : lLevels;
		if(CreateImage(0, mvSize, mPixelFormat, lImageLevels)==false) return false;

		std::vector<const unsigned char*> vData;
		std::vector<int> vSizes;
		for(int face=0; face<6; ++face)
		{
			cBitmap *pBmp = (*avBitmaps)[face];
			for(int level=0; level<lLevels; ++level)
			{
				cBitmapData *pData = pBmp->GetData(0, level);
				vData.push_back(pData->mpData);
				vSizes.push_back(pData->mlSize);
			}
		}
		return UploadImage(0, vData, vSizes, lLevels, 6, bGenerate);
	}

	//-----------------------------------------------------------------------

	bool cVulkanTexture::CreateFromRawData(const cVector3l &avSize,ePixelFormat aPixelFormat, unsigned char *apData)
	{
		DestroyImages();
		mvImages.resize(1);

		mvSize = avSize;
		mPixelFormat = aPixelFormat;
		if(mvSize.x<1)mvSize.x=1;
		if(mvSize.y<1)mvSize.y=1;
		if(mvSize.z<1)mvSize.z=1;
		mbIsCompressed = PixelFormatIsCompressed(aPixelFormat);

		bool bMips = mbUseMipMaps && mType != eTextureType_Rect && mbIsCompressed==false;
		int lLevels = bMips ? GetMipCount(mvSize) : 1;
		if(CreateImage(0, mvSize, aPixelFormat, lLevels)==false) return false;

		int lFaces = mType == eTextureType_CubeMap ? 6 : 1;
		std::vector<const unsigned char*> vData;
		std::vector<int> vSizes;
		int lDataSize = mvSize.x * mvSize.y * mvSize.z * GetBytesPerPixel(aPixelFormat);
		for(int i=0; i<lFaces; ++i)
		{
			vData.push_back(apData);	//Same data on every cube face
			vSizes.push_back(lDataSize);
		}

		//Mipmaps of data are made right away, render targets get them when rendered to
		return UploadImage(0, vData, vSizes, 1, lFaces, bMips && apData != NULL);
	}

	//-----------------------------------------------------------------------

	void cVulkanTexture::SetRawData(	int alLevel, const cVector3l& avOffset, const cVector3l& avSize,
										ePixelFormat aPixelFormat, void *apData)
	{
		if(mbContainsData==false || apData==NULL || mvImages.empty()) return;

		cVulkanImage& image = mvImages[0];
		if(alLevel >= image.mlMipLevels) return;

		cVulkanFormatInfo info;
		if(GetVulkanFormatInfo(aPixelFormat, &info)==false || info.mFormat != image.mFormat)
		{
			Warning("Texture '%s': SetRawData with a format that does not match the texture\n", msName.c_str());
			return;
		}
		if(info.mlDstBytes==0) return;	//Compressed sub uploads are not used

		cVector3l vSize = avSize;
		if(vSize.y<1) vSize.y=1;
		if(vSize.z<1) vSize.z=1;
		int lPixels = vSize.x * vSize.y * vSize.z;
		VkDeviceSize lBytes = (VkDeviceSize)lPixels * info.mlDstBytes;

		//Recorded into the frame so draws before this still see the old data, like in OpenGL
		mpGfx->EndRendering();
		VkCommandBuffer cmd = mpGfx->GetCommandBuffer();
		cVulkanRingAlloc staging = mpGfx->AllocRing(lBytes, 16);
		ConvertPixels(info, (const unsigned char*)apData, lPixels, (unsigned char*)staging.mpData);

		VkBufferImageCopy region = {};
		region.bufferOffset = staging.mlOffset;
		region.imageSubresource.aspectMask = mbDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.mipLevel = alLevel;
		region.imageSubresource.baseArrayLayer = 0;
		region.imageSubresource.layerCount = 1;
		region.imageOffset.x = avOffset.x;
		region.imageOffset.y = mType == eTextureType_1D ? 0 : avOffset.y;
		region.imageOffset.z = mType == eTextureType_3D ? avOffset.z : 0;
		region.imageExtent.width = vSize.x;
		region.imageExtent.height = mType == eTextureType_1D ? 1 : vSize.y;
		region.imageExtent.depth = mType == eTextureType_3D ? vSize.z : 1;
		vkCmdCopyBufferToImage(cmd, staging.mBuffer, image.mImage, VK_IMAGE_LAYOUT_GENERAL, 1, &region);

		mpGfx->FullBarrier();
	}

	//-----------------------------------------------------------------------

	void cVulkanTexture::Update(float afTimeStep)
	{
		if(mvImages.size() > 1)
		{
			float fMax = (float)(mvImages.size());
			mfTimeCount += afTimeStep * (1.0f/mfFrameTime) * mfTimeDir;

			if(mfTimeDir > 0)
			{
				if(mfTimeCount >= fMax)
				{
					if(mAnimMode == eTextureAnimMode_Loop)
					{
						mfTimeCount =0;
					}
					else
					{
						mfTimeCount = fMax - 1.0f;
						mfTimeDir = -1.0f;
					}
				}
			}
			else
			{
				if(mfTimeCount < 0)
				{
					mfTimeCount =1;
					mfTimeDir = 1.0f;
				}
			}
		}
	}

	//-----------------------------------------------------------------------

	bool cVulkanTexture::HasAnimation()
	{
		return mvImages.size() > 1;
	}

	void cVulkanTexture::NextFrame()
	{
		mfTimeCount += mfTimeDir;

		if(mfTimeDir > 0)
		{
			float fMax = (float)(mvImages.size());
			if(mfTimeCount >= fMax)
			{
				if(mAnimMode == eTextureAnimMode_Loop)
				{
					mfTimeCount =0;
				}
				else
				{
					mfTimeCount = fMax - 1.0f;
					mfTimeDir = -1.0f;
				}
			}
		}
		else
		{
			if(mfTimeCount < 0)
			{
				mfTimeCount =1;
				mfTimeDir = 1.0f;
			}
		}
	}

	void cVulkanTexture::PrevFrame()
	{
		mfTimeCount -= mfTimeDir;

		if(mfTimeDir < 0)
		{
			float fMax = (float)(mvImages.size());
			if(mfTimeCount >= fMax)
			{
				if(mAnimMode == eTextureAnimMode_Loop)
				{
					mfTimeCount =0;
				}
				else
				{
					mfTimeCount = fMax - 1.0f;
					mfTimeDir = -1.0f;
				}
			}
		}
		else
		{
			if(mfTimeCount < 0)
			{
				mfTimeCount =1;
				mfTimeDir = 1.0f;
			}
		}
	}

	float cVulkanTexture::GetT()
	{
		return cMath::Modulus(mfTimeCount,1.0f);
	}

	float cVulkanTexture::GetTimeCount()
	{
		return mfTimeCount;
	}

	void cVulkanTexture::SetTimeCount(float afX)
	{
		mfTimeCount = afX;
	}

	int cVulkanTexture::GetCurrentLowlevelHandle()
	{
		cVulkanImage *pImage = GetCurrentImage();
		return pImage ? (int)pImage->mlId : 0;
	}

	//-----------------------------------------------------------------------

	//Sampler state is read when the texture is bound, so these only store the values

	void cVulkanTexture::SetFilter(eTextureFilter aFilter)
	{
		mFilter = aFilter;
	}

	void cVulkanTexture::SetAnisotropyDegree(float afX)
	{
		if(mbContainsData==false) return;
		if(!mpLowLevelGraphics->GetCaps(eGraphicCaps_AnisotropicFiltering)) return;
		if(afX < 1.0f) return;
		if(afX > (float) mpLowLevelGraphics->GetCaps(eGraphicCaps_MaxAnisotropicFiltering)) return;

		mfAnisotropyDegree = afX;
	}

	void cVulkanTexture::SetWrapS(eTextureWrap aMode)
	{
		if(mType == eTextureType_Rect) return; //Rect only has one mode! (clamp to edge)
		mWrapS = aMode;
	}

	void cVulkanTexture::SetWrapT(eTextureWrap aMode)
	{
		if(mType == eTextureType_Rect) return;
		mWrapT = aMode;
	}

	void cVulkanTexture::SetWrapR(eTextureWrap aMode)
	{
		if(mType == eTextureType_Rect) return;
		mWrapR = aMode;
	}

	void cVulkanTexture::SetWrapSTR(eTextureWrap aMode)
	{
		if(mType == eTextureType_Rect) return;
		mWrapS = aMode;
		mWrapT = aMode;
		mWrapR = aMode;
	}

	void cVulkanTexture::SetCompareMode(eTextureCompareMode aMode)
	{
		mCompareMode = aMode;
	}

	void cVulkanTexture::SetCompareFunc(eTextureCompareFunc aFunc)
	{
		mCompareFunc = aFunc;
	}

	//-----------------------------------------------------------------------

	void cVulkanTexture::AutoGenerateMipmaps()
	{
		if(mbUseMipMaps==false || mbContainsData==false || mbDepth) return;
		if(mvImages[0].mlMipLevels <= 1) return;

		mpGfx->EndRendering();
		VkCommandBuffer cmd = mpGfx->GetCommandBuffer();
		for(size_t i=0; i<mvImages.size(); ++i) GenerateMipmaps(cmd, mvImages[i]);
	}

	//-----------------------------------------------------------------------

	cVulkanImage* cVulkanTexture::GetCurrentImage()
	{
		if(mbContainsData==false || mvImages.empty()) return NULL;

		if(mvImages.size() > 1)
		{
			int lFrame = (int) mfTimeCount;
			if(lFrame < 0) lFrame = 0;
			if(lFrame >= (int)mvImages.size()) lFrame = (int)mvImages.size()-1;
			return &mvImages[lFrame];
		}
		return &mvImages[0];
	}

	//-----------------------------------------------------------------------

	VkImageView cVulkanTexture::GetStorageView(iTexture *apTexture, VkFormat aFormat)
	{
		cVulkanTexture *pTexture = static_cast<cVulkanTexture*>(apTexture);
		if(pTexture==NULL || pTexture->GetVulkanFormat() != aFormat) return VK_NULL_HANDLE;
		return pTexture->GetAttachmentView(0,0);
	}

	//-----------------------------------------------------------------------

	VkImageView cVulkanTexture::GetAttachmentView(int alMipLevel, int alLayer)
	{
		if(mvImages.empty()) return VK_NULL_HANDLE;
		cVulkanImage& image = mvImages[0];

		int lKey = alMipLevel*1024 + alLayer;
		tVulkanImageViewMapIt it = image.m_mapAttachmentViews.find(lKey);
		if(it != image.m_mapAttachmentViews.end()) return it->second;

		VkImageViewCreateInfo viewInfo = {};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = image.mImage;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = image.mFormat;
		viewInfo.subresourceRange.aspectMask = mbDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.baseMipLevel = alMipLevel;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.baseArrayLayer = alLayer;
		viewInfo.subresourceRange.layerCount = 1;

		VkImageView view = VK_NULL_HANDLE;
		if(vkCreateImageView(mpGfx->GetDevice()->GetDevice(), &viewInfo, NULL, &view) != VK_SUCCESS)
		{
			Error("Could not create attachment view for texture '%s'\n", msName.c_str());
			return VK_NULL_HANDLE;
		}
		image.m_mapAttachmentViews.insert(tVulkanImageViewMap::value_type(lKey, view));
		return view;
	}

	//-----------------------------------------------------------------------

	static VkSamplerAddressMode GetAddressMode(eTextureWrap aWrap)
	{
		switch(aWrap)
		{
		case eTextureWrap_Repeat:			return VK_SAMPLER_ADDRESS_MODE_REPEAT;
		case eTextureWrap_Clamp:			return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		case eTextureWrap_ClampToEdge:		return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		case eTextureWrap_ClampToBorder:	return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
		}
		return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	}

	void cVulkanTexture::GetSamplerKey(cVulkanSamplerKey *apKey)
	{
		cVulkanSamplerKey& key = *apKey;
		cVulkanImage *pImage = GetCurrentImage();

		bool bRect = mType == eTextureType_Rect;
		bool bMips = mbUseMipMaps && !bRect && pImage && pImage->mlMipLevels > 1;

		key.mlHasMips = bMips ? 1 : 0;
		if(mFilter == eTextureFilter_Nearest)
		{
			key.mlMinFilter = VK_FILTER_NEAREST;
			key.mlMagFilter = VK_FILTER_NEAREST;
			key.mlMipMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		}
		else
		{
			key.mlMinFilter = VK_FILTER_LINEAR;
			key.mlMagFilter = VK_FILTER_LINEAR;
			key.mlMipMode = (mFilter == eTextureFilter_Trilinear && bMips) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
		}

		if(bRect)
		{
			key.mlUnnormalized = 1;
			key.mlWrap[0] = key.mlWrap[1] = key.mlWrap[2] = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			key.mlMipMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			return;
		}

		key.mlWrap[0] = GetAddressMode(mWrapS);
		key.mlWrap[1] = GetAddressMode(mWrapT);
		key.mlWrap[2] = GetAddressMode(mWrapR);

		if(mpGfx->GetDevice()->GetAnisotropySupported() && mfAnisotropyDegree > 1.0f && mFilter != eTextureFilter_Nearest)
			key.mfAnisotropy = mfAnisotropyDegree;

		if(mbDepth && mCompareMode == eTextureCompareMode_RToTexture)
		{
			key.mlCompare = 1;
			key.mlCompareOp = mCompareFunc == eTextureCompareFunc_GreaterOrEqual ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL;
		}
	}

	//-----------------------------------------------------------------------

	eVulkanSamplerType cVulkanTexture::GetSamplerType()
	{
		bool bShadow = mbDepth && mCompareMode == eTextureCompareMode_RToTexture;
		switch(mType)
		{
		case eTextureType_1D:		return bShadow ? eVulkanSamplerType_1DShadow : eVulkanSamplerType_1D;
		case eTextureType_2D:		return bShadow ? eVulkanSamplerType_2DShadow : eVulkanSamplerType_2D;
		case eTextureType_Rect:		return eVulkanSamplerType_Rect;
		case eTextureType_CubeMap:	return eVulkanSamplerType_Cube;
		case eTextureType_3D:		return eVulkanSamplerType_3D;
		}
		return eVulkanSamplerType_2D;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	//Box filter down to a smaller size, 8 bit channels only (the OpenGL backend used gluScaleImage)
	static void DownscaleImage(const unsigned char *apSrc, int alSrcW, int alSrcH, int alChannels,
								unsigned char *apDst, int alDstW, int alDstH)
	{
		int lStepX = alSrcW / alDstW;
		int lStepY = alSrcH / alDstH;
		if(lStepX < 1) lStepX = 1;
		if(lStepY < 1) lStepY = 1;

		for(int y=0; y<alDstH; ++y)
		for(int x=0; x<alDstW; ++x)
		{
			for(int c=0; c<alChannels; ++c)
			{
				unsigned int lSum = 0;
				int lCount = 0;
				for(int sy=0; sy<lStepY; ++sy)
				for(int sx=0; sx<lStepX; ++sx)
				{
					int lX = x*lStepX + sx;
					int lY = y*lStepY + sy;
					if(lX >= alSrcW || lY >= alSrcH) continue;
					lSum += apSrc[(lY*alSrcW + lX)*alChannels + c];
					++lCount;
				}
				apDst[(y*alDstW + x)*alChannels + c] = (unsigned char)(lCount ? (lSum + lCount/2) / lCount : 0);
			}
		}
	}

	//-----------------------------------------------------------------------

	bool cVulkanTexture::CreateFromBitmapToIndex(cBitmap* apBmp, int alIdx)
	{
		int lFaces = mType == eTextureType_CubeMap ? 6 : 1;
		if(mType == eTextureType_CubeMap && apBmp->GetNumOfImages()<6)
		{
			Error("Bitmap has to few images (%d) to create cubmap texture '%s'\n", apBmp->GetNumOfImages(),msName.c_str());
			return false;
		}

		cVector3l vSize = apBmp->GetSize();
		ePixelFormat format = apBmp->GetPixelFormat();
		int lNumOfMipMaps = apBmp->GetNumOfMipMaps();

		if((!cMath::IsPow2(vSize.x) || !cMath::IsPow2(vSize.y)) && mType != eTextureType_Rect)
		{
			Warning("Texture '%s' does not have a pow2 size!\n",msName.c_str());
		}

		mvSize = vSize;
		mPixelFormat = format;
		mbIsCompressed = PixelFormatIsCompressed(format);

		if(alIdx==0 && mbIsCompressed==false)
		{
			float vAvg[3];
			if(ComputeBitmapAverageColor(apBmp, vAvg))
			{
				mvAverageColor[0] = vAvg[0];
				mvAverageColor[1] = vAvg[1];
				mvAverageColor[2] = vAvg[2];
				mbHasAverageColor = true;
			}
		}
		if(mvSize.x<1) mvSize.x=1;
		if(mvSize.y<1) mvSize.y=1;
		if(mvSize.z<1) mvSize.z=1;

		////////////////////////////////
		// Size down scale (texture quality setting), same rules as the OpenGL backend
		int lStartMipMapLevel = 0;
		std::vector< std::vector<unsigned char> > vResizeData;

		if(	mlSizeDownScaleLevel > 0 && (mbIsCompressed==false || lNumOfMipMaps>1) && PixelFormatIsDepth(format) == false)
		{
			//Use a smaller mipmap as the top level
			if(lNumOfMipMaps > 1)
			{
				if(lNumOfMipMaps-1 < (int)mlSizeDownScaleLevel)
					lStartMipMapLevel = lNumOfMipMaps-1;
				else
					lStartMipMapLevel = (int)mlSizeDownScaleLevel;

				mvSize.x >>= lStartMipMapLevel;
				mvSize.y >>= lStartMipMapLevel;
				mvSize.z >>= lStartMipMapLevel;
				if(mvSize.x==0) mvSize.x =1;if(mvSize.y==0) mvSize.y =1;if(mvSize.z==0) mvSize.z =1;
			}
			//Scale the data (2D only)
			else if((mType == eTextureType_2D || mType == eTextureType_CubeMap) &&
					mvSize.x > mvMinDownScaleSize.x &&	mvSize.y > mvMinDownScaleSize.y &&
					PixelFormatIsFloatingPoint(format)==false)
			{
				cVector3l vNewSize = mvSize;
				for(int i=0; i<(int)mlSizeDownScaleLevel; ++i)
				{
					vNewSize.x >>= 1;
					vNewSize.y >>= 1;
					if(vNewSize.x <= mvMinDownScaleSize.x || mvSize.y <= mvMinDownScaleSize.y) break;
				}

				int lChannels = GetBytesPerPixel(format);
				vResizeData.resize(lFaces);
				for(int face=0; face<lFaces; ++face)
				{
					vResizeData[face].resize(vNewSize.x * vNewSize.y * lChannels);
					DownscaleImage(apBmp->GetData(face,0)->mpData, mvSize.x, mvSize.y, lChannels,
									&vResizeData[face][0], vNewSize.x, vNewSize.y);
				}
				mvSize = vNewSize;
			}
		}

		////////////////////////////////
		// Levels
		bool bRect = mType == eTextureType_Rect;
		int lLevels = (mbUseMipMaps && !bRect) ? lNumOfMipMaps - lStartMipMapLevel : 1;
		if(lLevels < 1) lLevels = 1;

		bool bGenerate = false;
		if(mbUseMipMaps && lNumOfMipMaps <= 1 && !bRect)
		{
			if(mbIsCompressed)
				mbUseMipMaps = false;
			else if(mType == eTextureType_1D || mType == eTextureType_2D || mType == eTextureType_CubeMap)
				bGenerate = true;
		}

		int lImageLevels = bGenerate ? GetMipCount(mvSize) : lLevels;
		if(CreateImage(alIdx, mvSize, format, lImageLevels)==false) return false;

		std::vector<const unsigned char*> vData;
		std::vector<int> vSizes;
		for(int face=0; face<lFaces; ++face)
		{
			for(int level=0; level<lLevels; ++level)
			{
				if(level==0 && vResizeData.empty()==false)
				{
					vData.push_back(&vResizeData[face][0]);
					vSizes.push_back((int)vResizeData[face].size());
				}
				else
				{
					cBitmapData *pData = apBmp->GetData(face, lStartMipMapLevel + level);
					vData.push_back(pData->mpData);
					vSizes.push_back(pData->mlSize);
				}
			}
		}

		return UploadImage(alIdx, vData, vSizes, lLevels, lFaces, bGenerate);
	}

	//-----------------------------------------------------------------------

	int cVulkanTexture::GetMipCount(const cVector3l& avSize)
	{
		int lMax = avSize.x;
		if(avSize.y > lMax) lMax = avSize.y;
		if(mType == eTextureType_3D && avSize.z > lMax) lMax = avSize.z;
		int lCount = 1;
		while(lMax > 1){ lMax >>= 1; ++lCount;}
		return lCount;
	}

	//-----------------------------------------------------------------------

	bool cVulkanTexture::CreateImage(int alIdx, const cVector3l& avSize, ePixelFormat aFormat, int alMipLevels)
	{
		cVulkanDevice *pDevice = mpGfx->GetDevice();
		cVulkanImage& image = mvImages[alIdx];

		cVulkanFormatInfo info;
		if(GetVulkanFormatInfo(aFormat, &info)==false)
		{
			Error("Texture '%s' has a pixel format (%d) the Vulkan backend does not support\n", msName.c_str(), aFormat);
			return false;
		}
		mbDepth = info.mbDepth;

		//Mipmaps are made with blits, only for formats that can be blitted
		int lMipLevels = alMipLevels;
		if(lMipLevels > 1 && info.mlBlockBytes==0)
		{
			VkFormatProperties props;
			vkGetPhysicalDeviceFormatProperties(pDevice->GetPhysicalDevice(), info.mFormat, &props);
			VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
			if((props.optimalTilingFeatures & needed) != needed && info.mbDepth==false) lMipLevels = 1;
		}

		bool bRenderTarget = mUsage == eTextureUsage_RenderTarget;
		int lLayers = mType == eTextureType_CubeMap ? 6 : 1;

		VkImageCreateInfo imageInfo = {};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.format = info.mFormat;
		imageInfo.extent.width = avSize.x;
		imageInfo.extent.height = mType == eTextureType_1D ? 1 : avSize.y;
		imageInfo.extent.depth = mType == eTextureType_3D ? avSize.z : 1;
		imageInfo.mipLevels = lMipLevels;
		imageInfo.arrayLayers = lLayers;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		imageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

		VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
		switch(mType)
		{
		case eTextureType_1D:		imageInfo.imageType = VK_IMAGE_TYPE_1D; viewType = VK_IMAGE_VIEW_TYPE_1D; break;
		case eTextureType_2D:
		case eTextureType_Rect:		imageInfo.imageType = VK_IMAGE_TYPE_2D; viewType = VK_IMAGE_VIEW_TYPE_2D; break;
		case eTextureType_CubeMap:	imageInfo.imageType = VK_IMAGE_TYPE_2D; viewType = VK_IMAGE_VIEW_TYPE_CUBE;
									imageInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT; break;
		case eTextureType_3D:		imageInfo.imageType = VK_IMAGE_TYPE_3D; viewType = VK_IMAGE_VIEW_TYPE_3D; break;
		}

		if(bRenderTarget)
		{
			imageInfo.usage |= info.mbDepth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
			if(mType == eTextureType_3D) imageInfo.flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;

			//Color render targets are also storage images where the format allows it (lighting passes read
			//the G-buffer and add to the accumulation buffer from compute shaders).
			if(info.mbDepth==false)
			{
				VkFormatProperties storageProps;
				vkGetPhysicalDeviceFormatProperties(pDevice->GetPhysicalDevice(), info.mFormat, &storageProps);
				if(storageProps.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)
					imageInfo.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
			}
		}
		//Copying the frame buffer into a texture needs nothing extra (transfer dst is always on)

		VmaAllocationCreateInfo allocInfo = {};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		VmaAllocation alloc = NULL;
		VkResult result = vmaCreateImage(pDevice->GetAllocator(), &imageInfo, &allocInfo, &image.mImage, &alloc, NULL);
		if(result != VK_SUCCESS)
		{
			Error("Could not create Vulkan image for texture '%s' (error %d)\n", msName.c_str(), result);
			image.mImage = VK_NULL_HANDLE;
			return false;
		}
		image.mpAlloc = alloc;
		image.mFormat = info.mFormat;
		image.mlMipLevels = lMipLevels;
		image.mlLayers = lLayers;
		image.mlId = glNextImageId++;

		//Sampling view
		VkImageViewCreateInfo viewInfo = {};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = image.mImage;
		viewInfo.viewType = viewType;
		viewInfo.format = info.mFormat;
		viewInfo.components = info.mSwizzle;
		viewInfo.subresourceRange.aspectMask = info.mbDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.levelCount = lMipLevels;
		viewInfo.subresourceRange.layerCount = lLayers;
		result = vkCreateImageView(pDevice->GetDevice(), &viewInfo, NULL, &image.mView);
		if(result != VK_SUCCESS)
		{
			Error("Could not create Vulkan image view for texture '%s' (error %d)\n", msName.c_str(), result);
			return false;
		}

		//Approximate memory use
		int lBytes = info.mlDstBytes ? avSize.x * avSize.y * (mType == eTextureType_3D ? avSize.z : 1) * info.mlDstBytes
									 : ((avSize.x+3)/4) * ((avSize.y+3)/4) * info.mlBlockBytes;
		mlMemorySize += lBytes * lLayers * (lMipLevels > 1 ? 4 : 3) / 3;

		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanTexture::ConvertPixels(const cVulkanFormatInfo& aInfo, const unsigned char *apSrc, int alPixels, unsigned char *apDst)
	{
		switch(aInfo.mConvert)
		{
		case eVulkanPixelConvert_None:
			memcpy(apDst, apSrc, (size_t)alPixels * aInfo.mlDstBytes);
			break;

		case eVulkanPixelConvert_AddAlpha8:
			for(int i=0; i<alPixels; ++i)
			{
				apDst[i*4+0] = apSrc[i*3+0];
				apDst[i*4+1] = apSrc[i*3+1];
				apDst[i*4+2] = apSrc[i*3+2];
				apDst[i*4+3] = 255;
			}
			break;

		case eVulkanPixelConvert_FloatToHalf:
			{
				const float *pSrc = (const float*)apSrc;
				unsigned short *pDst = (unsigned short*)apDst;
				int lDstChannels = aInfo.mlDstBytes / 2;
				int lSrcChannels = aInfo.mlSrcChannels;
				for(int i=0; i<alPixels; ++i)
				{
					for(int c=0; c<lDstChannels; ++c)
					{
						float fVal = c < lSrcChannels ? pSrc[i*lSrcChannels + c] : 1.0f;
						pDst[i*lDstChannels + c] = FloatToHalf(fVal);
					}
				}
			}
			break;

		case eVulkanPixelConvert_FloatPad:
			{
				const float *pSrc = (const float*)apSrc;
				float *pDst = (float*)apDst;
				for(int i=0; i<alPixels; ++i)
				{
					pDst[i*4+0] = pSrc[i*3+0];
					pDst[i*4+1] = pSrc[i*3+1];
					pDst[i*4+2] = pSrc[i*3+2];
					pDst[i*4+3] = 1.0f;
				}
			}
			break;
		}
	}

	//-----------------------------------------------------------------------

	bool cVulkanTexture::UploadImage(int alIdx, const std::vector<const unsigned char*>& avData, const std::vector<int>& avDataSize,
									 int alLevels, int alFaces, bool abGenerateMips)
	{
		cVulkanDevice *pDevice = mpGfx->GetDevice();
		cVulkanImage& image = mvImages[alIdx];

		cVulkanFormatInfo info;
		GetVulkanFormatInfo(mPixelFormat, &info);
		VkImageAspectFlags aspect = info.mbDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;

		////////////////////////////////
		// Set up where each level and face goes in the staging buffer
		std::vector<VkBufferImageCopy> vRegions;
		std::vector<int> vRegionData;	//Index in avData for each region
		VkDeviceSize lTotalSize = 0;

		int lUploadLevels = cMath::Min(alLevels, image.mlMipLevels);
		for(int face=0; face<alFaces; ++face)
		for(int level=0; level<lUploadLevels; ++level)
		{
			int lDataIdx = face*alLevels + level;
			if(avData[lDataIdx]==NULL) continue;

			VkBufferImageCopy region = {};
			region.bufferOffset = lTotalSize;
			region.imageSubresource.aspectMask = aspect;
			region.imageSubresource.mipLevel = level;
			region.imageSubresource.baseArrayLayer = face;
			region.imageSubresource.layerCount = 1;
			region.imageExtent.width = cMath::Max(mvSize.x >> level, 1);
			region.imageExtent.height = mType == eTextureType_1D ? 1 : cMath::Max(mvSize.y >> level, 1);
			region.imageExtent.depth = mType == eTextureType_3D ? cMath::Max(mvSize.z >> level, 1) : 1;
			vRegions.push_back(region);
			vRegionData.push_back(lDataIdx);

			VkDeviceSize lPixels = (VkDeviceSize)region.imageExtent.width * region.imageExtent.height * region.imageExtent.depth;
			lTotalSize += info.mlDstBytes ? lPixels*info.mlDstBytes : avDataSize[lDataIdx];
			lTotalSize = (lTotalSize + 15) & ~(VkDeviceSize)15;
		}

		////////////////////////////////
		// Fill the staging buffer
		VkBuffer stagingBuffer = VK_NULL_HANDLE;
		void *pStagingAlloc = NULL;
		if(vRegions.empty()==false)
		{
			void *pStagingData = NULL;
			if(pDevice->CreateMappedBuffer(lTotalSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, &stagingBuffer, &pStagingAlloc, &pStagingData)==false)
			{
				Error("Could not create staging buffer for texture '%s'\n", msName.c_str());
				return false;
			}

			for(size_t i=0; i<vRegions.size(); ++i)
			{
				const VkExtent3D& extent = vRegions[i].imageExtent;
				const unsigned char *pSrc = avData[vRegionData[i]];
				unsigned char *pDst = (unsigned char*)pStagingData + vRegions[i].bufferOffset;

				if(info.mlDstBytes)	ConvertPixels(info, pSrc, extent.width*extent.height*extent.depth, pDst);
				else				memcpy(pDst, pSrc, avDataSize[vRegionData[i]]);
			}
		}

		////////////////////////////////
		// Record and submit right away, the image is new so nothing recorded can be using it
		VkCommandBuffer cmd = pDevice->BeginSingleTimeCommands();

		cVulkanDevice::TransitionImage(	cmd, image.mImage, aspect, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
										VK_PIPELINE_STAGE_2_NONE, 0,
										VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

		if(vRegions.empty()==false)
		{
			vkCmdCopyBufferToImage(cmd, stagingBuffer, image.mImage, VK_IMAGE_LAYOUT_GENERAL, (unsigned int)vRegions.size(), &vRegions[0]);
		}
		//Images with no data start cleared (OpenGL leaves them undefined, zero is safer)
		else
		{
			VkImageSubresourceRange range = { aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS };
			if(info.mbDepth)
			{
				VkClearDepthStencilValue clear = { 1.0f, 0 };
				vkCmdClearDepthStencilImage(cmd, image.mImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
			}
			else
			{
				VkClearColorValue clear = {{ 0, 0, 0, 0 }};
				vkCmdClearColorImage(cmd, image.mImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
			}
		}
		cVulkanDevice::AddFullBarrier(cmd);

		if(abGenerateMips && info.mbDepth==false) GenerateMipmaps(cmd, image);

		pDevice->EndSingleTimeCommands(cmd);
		pDevice->DestroyBuffer(stagingBuffer, pStagingAlloc);

		mbContainsData = true;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanTexture::GenerateMipmaps(VkCommandBuffer aCmd, cVulkanImage& aImage)
	{
		VkFormatProperties props;
		vkGetPhysicalDeviceFormatProperties(mpGfx->GetDevice()->GetPhysicalDevice(), aImage.mFormat, &props);
		VkFilter filter = (props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;

		VkOffset3D srcSize = { mvSize.x, mType == eTextureType_1D ? 1 : mvSize.y, mType == eTextureType_3D ? mvSize.z : 1 };
		for(int level=1; level<aImage.mlMipLevels; ++level)
		{
			VkOffset3D dstSize = { cMath::Max(srcSize.x/2, 1), cMath::Max(srcSize.y/2, 1), cMath::Max(srcSize.z/2, 1) };

			VkImageBlit blit = {};
			blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			blit.srcSubresource.mipLevel = level-1;
			blit.srcSubresource.layerCount = aImage.mlLayers;
			blit.srcOffsets[1] = srcSize;
			blit.dstSubresource = blit.srcSubresource;
			blit.dstSubresource.mipLevel = level;
			blit.dstOffsets[1] = dstSize;
			vkCmdBlitImage(aCmd, aImage.mImage, VK_IMAGE_LAYOUT_GENERAL, aImage.mImage, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, filter);

			//The next level reads from this one
			cVulkanDevice::AddFullBarrier(aCmd);

			srcSize = dstSize;
		}
	}

	//-----------------------------------------------------------------------

	void cVulkanTexture::DestroyImages()
	{
		cVulkanDevice *pDevice = mpGfx->GetDevice();
		for(size_t i=0; i<mvImages.size(); ++i)
		{
			cVulkanImage& image = mvImages[i];
			for(tVulkanImageViewMapIt it = image.m_mapAttachmentViews.begin(); it != image.m_mapAttachmentViews.end(); ++it)
			{
				pDevice->DeferDelete(eVulkanDeferredType_ImageView, (unsigned long long)it->second);
			}
			pDevice->DeferDelete(eVulkanDeferredType_ImageView, (unsigned long long)image.mView);
			pDevice->DeferDelete(eVulkanDeferredType_Image, (unsigned long long)image.mImage, image.mpAlloc);
		}
		mvImages.clear();
		mbContainsData = false;
		mlMemorySize = 0;
	}

	//-----------------------------------------------------------------------

}
