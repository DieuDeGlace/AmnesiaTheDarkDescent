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

#include "impl/vulkan/LowLevelGraphicsVulkan.h"

#include "impl/vulkan/VulkanTexture.h"
#include "impl/vulkan/VulkanGpuProgram.h"
#include "impl/vulkan/VulkanVertexBuffer.h"
#include "impl/vulkan/VulkanFrameBuffer.h"
#include "impl/vulkan/VulkanOcclusionQuery.h"
#include "impl/SDLFontData.h"

#include "system/LowLevelSystem.h"
#include "system/Platform.h"
#include "system/String.h"
#include "math/Math.h"
#include "graphics/Bitmap.h"

#include "SDL2/SDL.h"
#include "SDL2/SDL_syswm.h"

#include <vma/vk_mem_alloc.h>

#include <assert.h>
#include <cstring>
#include <cstdlib>
#include <cmath>

namespace hpl {

	//Parts of a frame that are sent to the GPU at once, more than this are not timed
	static const int klMaxFrameParts = 48;

	//////////////////////////////////////////////////////////////////////////
	// HELPER CLASSES
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanVertexInput::cVulkanVertexInput()
	{
		for(int i=0; i<kVulkanAttrib_Count; ++i)
		{
			mvBuffer[i] = VK_NULL_HANDLE;
			mvOffset[i] = 0;
			mvStride[i] = 0;
			mvFormat[i] = VK_FORMAT_UNDEFINED;
		}
	}

	void cVulkanVertexInput::Set(int alLocation, VkBuffer aBuffer, VkDeviceSize alOffset, unsigned int alStride, VkFormat aFormat)
	{
		if(alLocation < 0 || alLocation >= kVulkanAttrib_Count) return;
		mvBuffer[alLocation] = aBuffer;
		mvOffset[alLocation] = alOffset;
		mvStride[alLocation] = alStride;
		mvFormat[alLocation] = aFormat;
	}

	//-----------------------------------------------------------------------

	cVulkanPipelineKey::cVulkanPipelineKey()
	{
		memset(this, 0, sizeof(cVulkanPipelineKey));
	}

	bool cVulkanPipelineKey::operator<(const cVulkanPipelineKey& aKey) const
	{
		return memcmp(this, &aKey, sizeof(cVulkanPipelineKey)) < 0;
	}

	cVulkanSamplerKey::cVulkanSamplerKey()
	{
		memset(this, 0, sizeof(cVulkanSamplerKey));
	}

	bool cVulkanSamplerKey::operator<(const cVulkanSamplerKey& aKey) const
	{
		return memcmp(this, &aKey, sizeof(cVulkanSamplerKey)) < 0;
	}

	//-----------------------------------------------------------------------

	cVulkanBackBuffer::cVulkanBackBuffer()
	{
		mColorImage = VK_NULL_HANDLE;
		mpColorAlloc = NULL;
		mColorView = VK_NULL_HANDLE;
		mDepthImage = VK_NULL_HANDLE;
		mpDepthAlloc = NULL;
		mDepthView = VK_NULL_HANDLE;
		mvSize = 0;
	}

	cVulkanRenderTarget::cVulkanRenderTarget()
	{
		mlColorNum = 0;
		mDepthView = VK_NULL_HANDLE;
		mStencilView = VK_NULL_HANDLE;
		mDepthFormat = VK_FORMAT_UNDEFINED;
		mStencilFormat = VK_FORMAT_UNDEFINED;
		mvSize = 0;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// ENUM CONVERSION
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	VkCompareOp GetVulkanCompareOp(int alFunc)
	{
		switch(alFunc)
		{
		case 0: return VK_COMPARE_OP_NEVER;
		case 1: return VK_COMPARE_OP_LESS;
		case 2: return VK_COMPARE_OP_LESS_OR_EQUAL;
		case 3: return VK_COMPARE_OP_GREATER;
		case 4: return VK_COMPARE_OP_GREATER_OR_EQUAL;
		case 5: return VK_COMPARE_OP_EQUAL;
		case 6: return VK_COMPARE_OP_NOT_EQUAL;
		case 7: return VK_COMPARE_OP_ALWAYS;
		}
		return VK_COMPARE_OP_ALWAYS;
	}

	static VkBlendFactor GetVulkanBlendFactor(eBlendFunc aFunc)
	{
		switch(aFunc)
		{
		case eBlendFunc_Zero:				return VK_BLEND_FACTOR_ZERO;
		case eBlendFunc_One:				return VK_BLEND_FACTOR_ONE;
		case eBlendFunc_SrcColor:			return VK_BLEND_FACTOR_SRC_COLOR;
		case eBlendFunc_OneMinusSrcColor:	return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
		case eBlendFunc_DestColor:			return VK_BLEND_FACTOR_DST_COLOR;
		case eBlendFunc_OneMinusDestColor:	return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
		case eBlendFunc_SrcAlpha:			return VK_BLEND_FACTOR_SRC_ALPHA;
		case eBlendFunc_OneMinusSrcAlpha:	return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		case eBlendFunc_DestAlpha:			return VK_BLEND_FACTOR_DST_ALPHA;
		case eBlendFunc_OneMinusDestAlpha:	return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
		case eBlendFunc_SrcAlphaSaturate:	return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
		}
		return VK_BLEND_FACTOR_ONE;
	}

	static VkStencilOp GetVulkanStencilOp(eStencilOp aOp)
	{
		switch(aOp)
		{
		case eStencilOp_Keep:			return VK_STENCIL_OP_KEEP;
		case eStencilOp_Zero:			return VK_STENCIL_OP_ZERO;
		case eStencilOp_Replace:		return VK_STENCIL_OP_REPLACE;
		case eStencilOp_Increment:		return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
		case eStencilOp_Decrement:		return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
		case eStencilOp_Invert:			return VK_STENCIL_OP_INVERT;
		case eStencilOp_IncrementWrap:	return VK_STENCIL_OP_INCREMENT_AND_WRAP;
		case eStencilOp_DecrementWrap:	return VK_STENCIL_OP_DECREMENT_AND_WRAP;
		}
		return VK_STENCIL_OP_KEEP;
	}

	static VkPrimitiveTopology GetVulkanTopology(eVertexBufferDrawType aType)
	{
		switch(aType)
		{
		case eVertexBufferDrawType_Tri:			return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		case eVertexBufferDrawType_TriStrip:	return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
		case eVertexBufferDrawType_TriFan:		return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
		case eVertexBufferDrawType_Quad:		return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;	//Converted before drawing
		case eVertexBufferDrawType_QuadStrip:	return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;	//Same vertex order as a quad strip
		case eVertexBufferDrawType_Line:		return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
		case eVertexBufferDrawType_LineLoop:	return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;		//Converted before drawing
		case eVertexBufferDrawType_LineStrip:	return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
		}
		return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	}

	//Sampler types that can read a texture of a type
	static bool SamplerTypeFits(eVulkanSamplerType aSampler, eVulkanSamplerType aTexture)
	{
		if(aSampler == aTexture) return true;
		if(aSampler == eVulkanSamplerType_2D && aTexture == eVulkanSamplerType_2DShadow) return true;
		if(aSampler == eVulkanSamplerType_2DShadow && aTexture == eVulkanSamplerType_2D) return true;
		if(aSampler == eVulkanSamplerType_1D && aTexture == eVulkanSamplerType_1DShadow) return true;
		if(aSampler == eVulkanSamplerType_1DShadow && aTexture == eVulkanSamplerType_1D) return true;
		return false;
	}

	static bool IsShadowSampler(eVulkanSamplerType aType)
	{
		return aType == eVulkanSamplerType_1DShadow || aType == eVulkanSamplerType_2DShadow;
	}

	//-----------------------------------------------------------------------

	//Floats per immediate mode vertex: pos 3, color 4, 5 tex coords of 3
	#define kImmediateStride (3 + 4 + 5*3)

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cLowLevelGraphicsVulkan::cLowLevelGraphicsVulkan()
	{
		mbAmbientOcclusionReady = false;
		mbAntiAliasingReady = false;
		mlBatchArraySize = 20000;
		mlVertexCount = 0;
		mlIndexCount = 0;
		mlBatchStride = 13;
		mpVertexArray = (float*)hplMalloc(sizeof(float) * mlBatchStride * mlBatchArraySize);
		mpIndexArray = (unsigned int*)hplMalloc(sizeof(unsigned int) * mlBatchArraySize);

		mvScreenSize = cVector2l(800,600);
		mlDisplay = 0;
		mbFullscreen = false;
		mbVSync = true;
		mfGammaCorrection = 1.0f;
		mbGrab = false;
		mpScreen = NULL;

		mSurface = VK_NULL_HANDLE;
		mDepthStencilFormat = VK_FORMAT_UNDEFINED;
		mDescriptorSetLayout = VK_NULL_HANDLE;
		mPipelineLayout = VK_NULL_HANDLE;
		mPipelineCache = VK_NULL_HANDLE;

		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			mvRingBuffer[i] = VK_NULL_HANDLE;
			mvRingAlloc[i] = NULL;
			mvRingData[i] = NULL;
			mvQueryPool[i] = VK_NULL_HANDLE;
			mvQueryPoolFrame[i] = 0xFFFFFFFF;
			mvFrameTimerPool[i] = VK_NULL_HANDLE;
			mvFrameTimersWritten[i] = 0;
			mvFrameParts[i] = -1;
		}
		mlRingSize = 32*1024*1024;
		mlRingGeneration = 0;
		mlUniformAlign = 256;
		mCurRingBuffer = VK_NULL_HANDLE;
		mpCurRingData = NULL;
		mlCurRingSize = 0;
		mlRingOffset = 0;

		mbRenderingActive = false;
		mCurrentCmd = VK_NULL_HANDLE;
		mbWorkRecorded = false;
		mLastPipeline = VK_NULL_HANDLE;
		mBoundPipeline = VK_NULL_HANDLE;
		mbDynamicStateDirty = true;

		mlQueryCount = 8192;
		mlQueryUsed = 0;
		mlActiveQuery = -1;
		mbQueryPoolFullWarned = false;

		for(int i=0; i<eVulkanFrameWait_LastEnum; ++i) mvFrameCpuTimes[i] = mvTotalCpuTimes[i] = 0;
		for(int i=0; i<eVulkanFrameTimer_LastEnum; ++i) mvTotalGpuTimes[i] = 0;
		mfTotalFrameTime = 0;
		mfFrameEndTime = 0;
		mfTotalGpuIdleTime = 0;
		mfLastQueryPollTime = 0;
		mlLastPolledQuery = -1;
		mlTimedFrames = 0;
		mlSlowFrames = 0;
		mlGpuTimedFrames = 0;

		mbClearMaskWarned = false;

		for(int i=0; i<eVulkanSamplerType_LastEnum; ++i) mvDummyTexture[i] = NULL;

		for(int i=0; i<eMatrix_LastEnum; ++i) mvMatrixStack[i].push_back(cMatrixf::Identity);
		for(int i=0; i<kMaxTextureUnits; ++i) mvCurrentTexture[i] = NULL;
		mpCurrentProgram = NULL;
		for(int i=0; i<5; ++i) mvImmediateTexCoord[i] = cVector3f(0,0,0);

		SetupDefaultState();
	}

	//-----------------------------------------------------------------------

	cLowLevelGraphicsVulkan::~cLowLevelGraphicsVulkan()
	{
		VkDevice device = mDevice.GetDevice();
		if(device)
		{
			if(mDevice.IsFrameStarted())
			{
				EndRendering();
				mDevice.EndFrame();
			}
			mDevice.WaitIdle();

			//Objects owned by the backend
			for(tVulkanProgramMapIt it = m_mapFixedFunctionPrograms.begin(); it != m_mapFixedFunctionPrograms.end(); ++it)
				hplDelete(it->second);
			m_mapFixedFunctionPrograms.clear();
			for(size_t i=0; i<mvFixedFunctionShaders.size(); ++i) hplDelete(mvFixedFunctionShaders[i]);
			mvFixedFunctionShaders.clear();

			for(int i=0; i<eVulkanSamplerType_LastEnum; ++i)
			{
				if(mvDummyTexture[i]) hplDelete(mvDummyTexture[i]);
				mvDummyTexture[i] = NULL;
			}

			for(tVulkanPipelineMapIt it = m_mapPipelines.begin(); it != m_mapPipelines.end(); ++it)
				vkDestroyPipeline(device, it->second, NULL);
			m_mapPipelines.clear();
			for(tVulkanSamplerMapIt it = m_mapSamplers.begin(); it != m_mapSamplers.end(); ++it)
				vkDestroySampler(device, it->second, NULL);
			m_mapSamplers.clear();

			if(mPipelineCache) vkDestroyPipelineCache(device, mPipelineCache, NULL);
			if(mPipelineLayout) vkDestroyPipelineLayout(device, mPipelineLayout, NULL);
			if(mDescriptorSetLayout) vkDestroyDescriptorSetLayout(device, mDescriptorSetLayout, NULL);

			for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
			{
				if(mvQueryPool[i]) vkDestroyQueryPool(device, mvQueryPool[i], NULL);
				if(mvFrameTimerPool[i]) vkDestroyQueryPool(device, mvFrameTimerPool[i], NULL);
				mDevice.DestroyBuffer(mvRingBuffer[i], mvRingAlloc[i]);
			}

			mLighting.Destroy();
			mAmbientOcclusion.Destroy();
			mToneMapping.Destroy();
			mAntiAliasing.Destroy();

			DestroyBackBuffer();
			mSwapChain.Destroy();
		}
		if(mSurface && mDevice.GetInstance())
		{
			vkDestroySurfaceKHR(mDevice.GetInstance(), mSurface, NULL);
			mSurface = VK_NULL_HANDLE;
		}
		mDevice.Destroy();

		hplFree(mpVertexArray);
		hplFree(mpIndexArray);

		if(mpScreen) SDL_DestroyWindow(mpScreen);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// GENERAL SETUP
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::Init(	int alWidth, int alHeight, int alDisplay, int alBpp, int abFullscreen, int alMultisampling,
										eGpuProgramFormat aGpuProgramFormat,const tString& asWindowCaption,
										const cVector2l &avWindowPos)
	{
		mvScreenSize.x = alWidth;
		mvScreenSize.y = alHeight;
		mlDisplay = alDisplay;
		mbFullscreen = abFullscreen ? true : false;

		if(alMultisampling > 0) Log(" Multisampling is not supported by the Vulkan renderer yet, turned off\n");

		////////////////////////////////
		// Window, no OpenGL context
		unsigned int lFlags = 0;
		if(alWidth == 0 && alHeight == 0)
		{
			mvScreenSize = cVector2l(800,600);
			lFlags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
		}
		else if(abFullscreen)
		{
			lFlags |= SDL_WINDOW_FULLSCREEN;
		}

		Log(" Setting video mode: %d x %d - %d bpp\n",alWidth, alHeight, alBpp);
		mpScreen = SDL_CreateWindow(asWindowCaption.c_str(),
									SDL_WINDOWPOS_CENTERED_DISPLAY(mlDisplay), SDL_WINDOWPOS_CENTERED_DISPLAY(mlDisplay),
									mvScreenSize.x, mvScreenSize.y, lFlags);
		if(mpScreen==NULL)
		{
			Error("Could not set display mode setting a lower one! %s\n", SDL_GetError());
			mvScreenSize = cVector2l(640,480);
			mpScreen = SDL_CreateWindow(asWindowCaption.c_str(),
										SDL_WINDOWPOS_CENTERED_DISPLAY(mlDisplay), SDL_WINDOWPOS_CENTERED_DISPLAY(mlDisplay),
										mvScreenSize.x, mvScreenSize.y, lFlags);
			if(mpScreen==NULL)
			{
				FatalError("Unable to initialize display! %s\n", SDL_GetError());
				return false;
			}
			cPlatform::CreateMessageBox(_W("Warning!"),_W("Could not set displaymode and 640x480 is used instead!\n"));
		}
		{
			int w,h;
			SDL_GetWindowSize(mpScreen, &w, &h);
			mvScreenSize = cVector2l(w, h);
		}
		if(mbGrab) SetWindowGrab(true);

		SDL_SysWMinfo wmInfo;
		SDL_VERSION(&wmInfo.version);
		if(SDL_GetWindowWMInfo(mpScreen, &wmInfo)==SDL_FALSE)
		{
			FatalError("Could not get the native window: %s\n", SDL_GetError());
			return false;
		}
		void *pNativeWindow = NULL;
	#ifdef WIN32
		pNativeWindow = wmInfo.info.win.window;
	#endif

		////////////////////////////////
		// Vulkan. The DLLs are loaded when first used, so check that they exist
	#ifdef WIN32
		if(SDL_LoadObject("vulkan-1.dll")==NULL || SDL_LoadObject("shaderc_shared.dll")==NULL)
		{
			FatalError("Could not load the Vulkan libraries: %s\n", SDL_GetError());
			return false;
		}
	#endif

		const char *pValidation = getenv("HPL_VULKAN_VALIDATION");
		bool bValidation = pValidation && pValidation[0]=='1';

		std::vector<const char*> vExtensions;
		cVulkanSwapChain::GetInstanceExtensions(vExtensions);
		if(mDevice.CreateInstance(vExtensions, bValidation)==false)
		{
			FatalError("Could not create a Vulkan instance! Is a Vulkan 1.3 driver installed?\n");
			return false;
		}

		mSurface = cVulkanSwapChain::CreateSurface(mDevice.GetInstance(), pNativeWindow);
		if(mSurface == VK_NULL_HANDLE)
		{
			FatalError("Could not create a Vulkan surface for the window!\n");
			return false;
		}

		if(InitDevice(mSurface, bValidation)==false) return false;

		if(mSwapChain.Create(&mDevice, mSurface, mvScreenSize.x, mvScreenSize.y, mbVSync)==false)
		{
			FatalError("Could not create the Vulkan swap chain!\n");
			return false;
		}
		if(CreateBackBuffer(mvScreenSize.x, mvScreenSize.y)==false) return false;

		mShaderCompiler.SetCacheDir(_W("vulkan_shader_cache"));

		SetupDefaultState();
		ShowCursor(false);

		mfGammaCorrection = 1.0f;
		SDL_SetWindowBrightness(mpScreen, mfGammaCorrection);

		return true;
	}

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::InitOffscreen(int alWidth, int alHeight, bool abValidation)
	{
		mvScreenSize = cVector2l(alWidth, alHeight);

		std::vector<const char*> vExtensions;
		if(mDevice.CreateInstance(vExtensions, abValidation)==false) return false;
		if(InitDevice(VK_NULL_HANDLE, abValidation)==false) return false;
		if(CreateBackBuffer(alWidth, alHeight)==false) return false;

		SetupDefaultState();
		return true;
	}

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::InitDevice(VkSurfaceKHR aSurface, bool abValidation)
	{
		cVulkanDeviceSettings settings;
		settings.mbValidation = abValidation;
		settings.mSurface = aSurface;
		if(mDevice.Init(settings)==false)
		{
			FatalError("Could not set up a Vulkan device! The Vulkan renderer needs Vulkan 1.3 with BC texture compression.\n");
			return false;
		}
		VkDevice device = mDevice.GetDevice();
		const VkPhysicalDeviceProperties& props = mDevice.GetProperties();

		////////////////////////////////
		// Depth stencil format (24/8 in OpenGL)
		VkFormatProperties formatProps;
		vkGetPhysicalDeviceFormatProperties(mDevice.GetPhysicalDevice(), VK_FORMAT_D32_SFLOAT_S8_UINT, &formatProps);
		if(formatProps.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
			mDepthStencilFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
		else
			mDepthStencilFormat = VK_FORMAT_D24_UNORM_S8_UINT;

		if(CreatePipelineLayout()==false) return false;

		VkPipelineCacheCreateInfo cacheInfo = {};
		cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
		vkCreatePipelineCache(device, &cacheInfo, NULL, &mPipelineCache);

		////////////////////////////////
		// Ring buffers and query pools, one per frame in flight
		mlUniformAlign = props.limits.minUniformBufferOffsetAlignment;
		if(mlUniformAlign < 16) mlUniformAlign = 16;

		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			if(CreateRingBlock(mlRingSize, &mvRingBuffer[i], &mvRingAlloc[i], &mvRingData[i])==false)
			{
				FatalError("Could not create the Vulkan ring buffer!\n");
				return false;
			}

			VkQueryPoolCreateInfo queryInfo = {};
			queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			queryInfo.queryType = VK_QUERY_TYPE_OCCLUSION;
			queryInfo.queryCount = mlQueryCount;
			vkCreateQueryPool(device, &queryInfo, NULL, &mvQueryPool[i]);

			queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
			queryInfo.queryCount = eVulkanFrameTimer_LastEnum + klMaxFrameParts*2;
			if(props.limits.timestampComputeAndGraphics) vkCreateQueryPool(device, &queryInfo, NULL, &mvFrameTimerPool[i]);
		}

		CreateDummyTextures();

		if(mLighting.Init(this, &mDevice)==false) Warning("Could not initialize ray traced lighting, only the normal lights are used\n");
		mbAmbientOcclusionReady = mAmbientOcclusion.Init(this, &mDevice);
		if(mToneMapping.Init(this, &mDevice)==false) Warning("Vulkan: could not create tone mapping, bright light is cut off\n");
		mbAntiAliasingReady = mAntiAliasing.Init(this, &mDevice);

		Log("  Vulkan device: %s\n", props.deviceName);
		Log("  Vulkan API: %d.%d.%d, driver %u\n", VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
				VK_VERSION_PATCH(props.apiVersion), props.driverVersion);
		Log("  Depth stencil format: %d\n", mDepthStencilFormat);
		Log("  Anisotropic filtering: %d (max %d)\n", GetCaps(eGraphicCaps_AnisotropicFiltering), GetCaps(eGraphicCaps_MaxAnisotropicFiltering));
		return true;
	}

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::CreateRingBlock(VkDeviceSize alSize, VkBuffer *apBuffer, void **apAlloc, unsigned char **apData)
	{
		VkBufferUsageFlags usage =	VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
									VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		return mDevice.CreateMappedBuffer(alSize, usage, false, apBuffer, apAlloc, (void**)apData);
	}

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::CreatePipelineLayout()
	{
		std::vector<VkDescriptorSetLayoutBinding> vBindings;

		VkDescriptorSetLayoutBinding binding = {};
		binding.descriptorCount = 1;

		binding.binding = kVulkanBinding_VertexUniforms;
		binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
		vBindings.push_back(binding);

		binding.binding = kVulkanBinding_FragmentUniforms;
		binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		vBindings.push_back(binding);

		binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		for(int i=0; i<kVulkanMaxFragmentSamplers; ++i)
		{
			binding.binding = kVulkanBinding_FragmentSamplers + i;
			binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
			vBindings.push_back(binding);
		}
		for(int i=0; i<kVulkanMaxVertexSamplers; ++i)
		{
			binding.binding = kVulkanBinding_VertexSamplers + i;
			binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
			vBindings.push_back(binding);
		}

		VkDescriptorSetLayoutCreateInfo layoutInfo = {};
		layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
		layoutInfo.bindingCount = (unsigned int)vBindings.size();
		layoutInfo.pBindings = &vBindings[0];
		if(vkCreateDescriptorSetLayout(mDevice.GetDevice(), &layoutInfo, NULL, &mDescriptorSetLayout) != VK_SUCCESS)
		{
			FatalError("Could not create the Vulkan descriptor set layout!\n");
			return false;
		}

		VkPipelineLayoutCreateInfo pipelineLayoutInfo = {};
		pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipelineLayoutInfo.setLayoutCount = 1;
		pipelineLayoutInfo.pSetLayouts = &mDescriptorSetLayout;
		if(vkCreatePipelineLayout(mDevice.GetDevice(), &pipelineLayoutInfo, NULL, &mPipelineLayout) != VK_SUCCESS)
		{
			FatalError("Could not create the Vulkan pipeline layout!\n");
			return false;
		}
		return true;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::CreateDummyTextures()
	{
		//What OpenGL gives for a unit with no complete texture: (0,0,0,1)
		unsigned char vBlack[4] = { 0, 0, 0, 255 };

		static const eTextureType vTypes[eVulkanSamplerType_LastEnum] = {
			eTextureType_1D, eTextureType_2D, eTextureType_Rect, eTextureType_CubeMap, eTextureType_3D, eTextureType_1D, eTextureType_2D };

		for(int i=0; i<eVulkanSamplerType_LastEnum; ++i)
		{
			cVulkanTexture *pTex = hplNew(cVulkanTexture, ("VulkanDummy", vTypes[i], eTextureUsage_Normal, this));
			pTex->SetUseMipMaps(false);
			if(IsShadowSampler((eVulkanSamplerType)i))
			{
				//Depth 1, so the comparison passes
				pTex->CreateFromRawData(cVector3l(1,1,1), ePixelFormat_Depth32, NULL);
				pTex->SetCompareMode(eTextureCompareMode_RToTexture);
				pTex->SetCompareFunc(eTextureCompareFunc_LessOrEqual);
			}
			else
			{
				pTex->CreateFromRawData(cVector3l(1,1,1), ePixelFormat_RGBA, vBlack);
			}
			pTex->SetWrapSTR(eTextureWrap_ClampToEdge);
			pTex->SetFilter(eTextureFilter_Nearest);
			mvDummyTexture[i] = pTex;
		}
	}

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::CreateBackBuffer(int alWidth, int alHeight)
	{
		cVulkanDevice *pDevice = &mDevice;
		mBackBuffer.mvSize = cVector2l(alWidth, alHeight);

		VkImageCreateInfo imageInfo = {};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.extent.width = alWidth;
		imageInfo.extent.height = alHeight;
		imageInfo.extent.depth = 1;
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VmaAllocationCreateInfo allocInfo = {};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		//Color
		imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
		imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		VmaAllocation colorAlloc = NULL;
		if(vmaCreateImage(pDevice->GetAllocator(), &imageInfo, &allocInfo, &mBackBuffer.mColorImage, &colorAlloc, NULL) != VK_SUCCESS)
		{
			FatalError("Could not create the Vulkan back buffer!\n");
			return false;
		}
		mBackBuffer.mpColorAlloc = colorAlloc;

		//Depth and stencil
		imageInfo.format = mDepthStencilFormat;
		imageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		VmaAllocation depthAlloc = NULL;
		if(vmaCreateImage(pDevice->GetAllocator(), &imageInfo, &allocInfo, &mBackBuffer.mDepthImage, &depthAlloc, NULL) != VK_SUCCESS)
		{
			FatalError("Could not create the Vulkan depth buffer!\n");
			return false;
		}
		mBackBuffer.mpDepthAlloc = depthAlloc;

		VkImageViewCreateInfo viewInfo = {};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.layerCount = 1;

		viewInfo.image = mBackBuffer.mColorImage;
		viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		vkCreateImageView(pDevice->GetDevice(), &viewInfo, NULL, &mBackBuffer.mColorView);

		viewInfo.image = mBackBuffer.mDepthImage;
		viewInfo.format = mDepthStencilFormat;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		vkCreateImageView(pDevice->GetDevice(), &viewInfo, NULL, &mBackBuffer.mDepthView);

		//Into the general layout, cleared like OpenGL does at start
		VkCommandBuffer cmd = pDevice->BeginSingleTimeCommands();
		cVulkanDevice::TransitionImage(cmd, mBackBuffer.mColorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
										VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
		cVulkanDevice::TransitionImage(cmd, mBackBuffer.mDepthImage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
										VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
										VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

		VkClearColorValue clearColor = {{ 0, 0, 0, 0 }};
		VkImageSubresourceRange colorRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		vkCmdClearColorImage(cmd, mBackBuffer.mColorImage, VK_IMAGE_LAYOUT_GENERAL, &clearColor, 1, &colorRange);
		VkClearDepthStencilValue clearDepth = { 1.0f, 0 };
		VkImageSubresourceRange depthRange = { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1 };
		vkCmdClearDepthStencilImage(cmd, mBackBuffer.mDepthImage, VK_IMAGE_LAYOUT_GENERAL, &clearDepth, 1, &depthRange);

		cVulkanDevice::AddFullBarrier(cmd);
		pDevice->EndSingleTimeCommands(cmd);

		return true;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::DestroyBackBuffer()
	{
		VkDevice device = mDevice.GetDevice();
		if(device==VK_NULL_HANDLE) return;

		if(mBackBuffer.mColorView) vkDestroyImageView(device, mBackBuffer.mColorView, NULL);
		if(mBackBuffer.mDepthView) vkDestroyImageView(device, mBackBuffer.mDepthView, NULL);
		if(mBackBuffer.mColorImage) vmaDestroyImage(mDevice.GetAllocator(), mBackBuffer.mColorImage, (VmaAllocation)mBackBuffer.mpColorAlloc);
		if(mBackBuffer.mDepthImage) vmaDestroyImage(mDevice.GetAllocator(), mBackBuffer.mDepthImage, (VmaAllocation)mBackBuffer.mpDepthAlloc);
		mBackBuffer = cVulkanBackBuffer();
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetupDefaultState()
	{
		//Same as the OpenGL backend sets up
		for(int i=0; i<4; ++i) mvColorWrite[i] = true;
		mbDepthWrite = true;

		mbCullActive = true;
		mCullMode = eCullMode_CounterClockwise;

		mbDepthTestActive = true;
		mDepthTestFunc = eDepthTestFunc_LessOrEqual;

		mbAlphaTestActive = false;
		mAlphaTestFunc = eAlphaTestFunc_GreaterOrEqual;
		mfAlphaTestFuncRef = 0.6f;

		mbStencilActive = false;
		mlStencilWriteMask = 0xFFFFFFFF;
		for(int i=0; i<2; ++i)
		{
			mvStencilFunc[i] = eStencilFunc_Always;
			mvStencilFailOp[i] = eStencilOp_Keep;
			mvStencilZFailOp[i] = eStencilOp_Keep;
			mvStencilZPassOp[i] = eStencilOp_Keep;
		}
		mlStencilRef = 0;
		mlStencilMask = 0xFFFFFFFF;

		mbScissorActive = false;
		mvScissorPos = 0;
		mvScissorSize = mvScreenSize;

		for(int i=0; i<kMaxClipPlanes; ++i)
		{
			mvClipPlanes[i] = cPlanef(0,0,0,0);
			mvClipPlanesEye[i] = cPlanef(0,0,0,0);
			mvClipPlaneActive[i] = false;
		}

		mCurrentColor = cColor(1,1,1,1);
		mbBlendActive = false;
		mvBlendFunc[0] = eBlendFunc_One;
		mvBlendFunc[1] = eBlendFunc_Zero;
		mvBlendFunc[2] = eBlendFunc_One;
		mvBlendFunc[3] = eBlendFunc_Zero;

		mbPolygonOffsetActive = false;
		mfPolygonOffsetBias = 0;
		mfPolygonOffsetSlope = 0;

		mClearColor = cColor(0,0,0,0);
		mfClearDepth = 1.0f;
		mlClearStencil = 0;

		mpFrameBuffer = NULL;
		mvFrameBufferPos = 0;
		mvFrameBufferSize = mvScreenSize;
		mvFrameBufferTotalSize = mvScreenSize;

		mbDynamicStateDirty = true;
	}

	//-----------------------------------------------------------------------

	int cLowLevelGraphicsVulkan::GetCaps(eGraphicCaps aType)
	{
		switch(aType)
		{
		case eGraphicCaps_TextureTargetRectangle:	return 1;
		case eGraphicCaps_VertexBufferObject:		return 1;
		case eGraphicCaps_TwoSideStencil:			return 1;
		case eGraphicCaps_MaxTextureImageUnits:		return kVulkanMaxFragmentSamplers;
		case eGraphicCaps_MaxTextureCoordUnits:		return kMaxTextureUnits;
		case eGraphicCaps_MaxUserClipPlanes:		return 4;
		case eGraphicCaps_AnisotropicFiltering:		return mDevice.GetDevice() && mDevice.GetAnisotropySupported() ? 1 : 0;
		case eGraphicCaps_MaxAnisotropicFiltering:
			if(mDevice.GetDevice()==VK_NULL_HANDLE || mDevice.GetAnisotropySupported()==false) return 0;
			return (int)mDevice.GetProperties().limits.maxSamplerAnisotropy;
		case eGraphicCaps_Multisampling:			return 0;
		case eGraphicCaps_TextureCompression:		return 1;
		case eGraphicCaps_TextureCompression_DXTC:	return 1;
		case eGraphicCaps_AutoGenerateMipMaps:		return 1;
		case eGraphicCaps_RenderToTexture:			return 1;
		case eGraphicCaps_MaxDrawBuffers:			return kMaxDrawColorBuffers;
		case eGraphicCaps_PackedDepthStencil:		return 1;
		case eGraphicCaps_TextureFloat:				return 1;
		case eGraphicCaps_PolygonOffset:			return 1;
		case eGraphicCaps_ShaderModel_2:			return 1;
		case eGraphicCaps_ShaderModel_3:			return mbForceShaderModel3And4Off ? 0 : 1;
		case eGraphicCaps_ShaderModel_4:			return mbForceShaderModel3And4Off ? 0 : 1;
		case eGraphicCaps_OGL_ATIFragmentShader:	return 0;
		case eGraphicCaps_MaxColorRenderTargets:	return kMaxDrawColorBuffers;
		}
		return 0;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::ShowCursor(bool abX)
	{
		SDL_ShowCursor(abX ? SDL_ENABLE : SDL_DISABLE);
	}

	void cLowLevelGraphicsVulkan::SetWindowGrab(bool abX)
	{
		mbGrab = abX;
		if(mpScreen) SDL_SetWindowGrab(mpScreen, abX ? SDL_TRUE : SDL_FALSE);
	}

	void cLowLevelGraphicsVulkan::SetRelativeMouse(bool abX)
	{
		SDL_SetRelativeMouseMode(abX ? SDL_TRUE : SDL_FALSE);
	}

	void cLowLevelGraphicsVulkan::SetWindowCaption(const tString &asName)
	{
		if(mpScreen) SDL_SetWindowTitle(mpScreen, asName.c_str());
	}

	bool cLowLevelGraphicsVulkan::GetWindowMouseFocus()
	{
		return mpScreen && (SDL_GetWindowFlags(mpScreen) & SDL_WINDOW_MOUSE_FOCUS) != 0;
	}

	bool cLowLevelGraphicsVulkan::GetWindowInputFocus()
	{
		return mpScreen && (SDL_GetWindowFlags(mpScreen) & SDL_WINDOW_INPUT_FOCUS) != 0;
	}

	bool cLowLevelGraphicsVulkan::GetWindowIsVisible()
	{
		return mpScreen && (SDL_GetWindowFlags(mpScreen) & SDL_WINDOW_SHOWN) != 0;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetVsyncActive(bool abX, bool abAdaptive)
	{
		if(mbVSync == abX) return;
		mbVSync = abX;

		if(mSurface && mDevice.GetDevice())
		{
			if(mDevice.IsFrameStarted())
			{
				EndRendering();
				mDevice.EndFrame();
			}
			mDevice.WaitIdle();
			mSwapChain.Recreate(mvScreenSize.x, mvScreenSize.y, mbVSync);
		}
	}

	void cLowLevelGraphicsVulkan::SetMultisamplingActive(bool abX)
	{
	}

	void cLowLevelGraphicsVulkan::SetGammaCorrection(float afX)
	{
		mfGammaCorrection = afX;
		if(mpScreen) SDL_SetWindowBrightness(mpScreen, mfGammaCorrection);
	}

	float cLowLevelGraphicsVulkan::GetGammaCorrection()
	{
		return mfGammaCorrection;
	}

	cVector2f cLowLevelGraphicsVulkan::GetScreenSizeFloat()
	{
		return cVector2f((float)mvScreenSize.x, (float)mvScreenSize.y);
	}

	const cVector2l& cLowLevelGraphicsVulkan::GetScreenSizeInt()
	{
		return mvScreenSize;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// DATA CREATION
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	iFontData* cLowLevelGraphicsVulkan::CreateFontData(const tString &asName)
	{
		return hplNew( cSDLFontData, (asName, this) );
	}

	iTexture* cLowLevelGraphicsVulkan::CreateTexture(const tString &asName, eTextureType aType, eTextureUsage aUsage)
	{
		return hplNew( cVulkanTexture, (asName, aType, aUsage, this) );
	}

	iVertexBuffer* cLowLevelGraphicsVulkan::CreateVertexBuffer(	eVertexBufferType aType,
																eVertexBufferDrawType aDrawType,
																eVertexBufferUsageType aUsageType,
																int alReserveVtxSize,int alReserveIdxSize)
	{
		return hplNew( cVulkanVertexBuffer, (this, aType, aDrawType, aUsageType, alReserveVtxSize, alReserveIdxSize) );
	}

	iGpuProgram* cLowLevelGraphicsVulkan::CreateGpuProgram(const tString& asName)
	{
		return hplNew( cVulkanProgram, (asName, this) );
	}

	iGpuShader* cLowLevelGraphicsVulkan::CreateGpuShader(const tString& asName, eGpuShaderType aType)
	{
		return hplNew( cVulkanShader, (asName, aType, this) );
	}

	iFrameBuffer* cLowLevelGraphicsVulkan::CreateFrameBuffer(const tString& asName)
	{
		cVulkanFrameBuffer *pFrameBuffer = hplNew( cVulkanFrameBuffer, (asName, this) );
		mvFrameBuffers.push_back(pFrameBuffer);
		return pFrameBuffer;
	}

	iDepthStencilBuffer* cLowLevelGraphicsVulkan::CreateDepthStencilBuffer(const cVector2l& avSize, int alDepthBits, int alStencilBits)
	{
		return hplNew( cVulkanDepthStencilBuffer, (this, avSize, alDepthBits, alStencilBits) );
	}

	iOcclusionQuery* cLowLevelGraphicsVulkan::CreateOcclusionQuery()
	{
		return hplNew( cVulkanOcclusionQuery, (this) );
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// FRAME CONTROL
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::BeginFrameIfNeeded()
	{
		if(mDevice.IsFrameStarted()) return;

		const double fStartTime = GetTimeInMs();
		if(mfFrameEndTime > 0) mvFrameCpuTimes[eVulkanFrameWait_NextFrame] += fStartTime - mfFrameEndTime;
		mCurrentCmd = mDevice.BeginFrame();
		mvFrameCpuTimes[eVulkanFrameWait_Fence] += GetTimeInMs() - fStartTime;
		mbRenderingActive = false;
		mlActiveQuery = -1;

		OnNewCommandBuffer();
		ResetRingForFrame();

		//The GPU is done with the frame that used the pool before, so it can be reset by the CPU
		int lIdx = mDevice.GetCurrentFrameIndex();
		vkResetQueryPool(mDevice.GetDevice(), mvQueryPool[lIdx], 0, mlQueryCount);
		mvQueryPoolFrame[lIdx] = mDevice.GetFrameCount();
		mlQueryUsed = 0;

		ReadFrameTimers();
		WriteFramePartTimer(false);
		WriteFrameTimer(eVulkanFrameTimer_Start);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::OnNewCommandBuffer()
	{
		//Nothing is kept from the last command buffer
		mBoundPipeline = VK_NULL_HANDLE;
		mbDynamicStateDirty = true;
		mbWorkRecorded = false;
	}

	//-----------------------------------------------------------------------

	VkCommandBuffer cLowLevelGraphicsVulkan::GetCommandBuffer()
	{
		BeginFrameIfNeeded();
		mbWorkRecorded = true;
		return mCurrentCmd;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::ResetRingForFrame()
	{
		int lIdx = mDevice.GetCurrentFrameIndex();
		mCurRingBuffer = mvRingBuffer[lIdx];
		mpCurRingData = mvRingData[lIdx];
		mlCurRingSize = mlRingSize;
		mlRingOffset = 0;
		++mlRingGeneration;
	}

	//-----------------------------------------------------------------------

	cVulkanRingAlloc cLowLevelGraphicsVulkan::AllocRing(VkDeviceSize alSize, VkDeviceSize alAlign)
	{
		BeginFrameIfNeeded();

		if(alAlign < 4) alAlign = 4;
		VkDeviceSize lOffset = ((mlRingOffset + alAlign - 1) / alAlign) * alAlign;

		//Full, take an extra block that is freed when the GPU is done with this frame
		if(lOffset + alSize > mlCurRingSize)
		{
			VkDeviceSize lBlockSize = alSize > mlRingSize ? alSize : mlRingSize;
			VkBuffer buffer;
			void *pAlloc;
			unsigned char *pData;
			if(CreateRingBlock(lBlockSize, &buffer, &pAlloc, &pData)==false)
			{
				FatalError("Out of memory for the Vulkan ring buffer (%d bytes)\n", (int)lBlockSize);
				cVulkanRingAlloc failed = { VK_NULL_HANDLE, 0, NULL };
				return failed;
			}
			mDevice.DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)buffer, pAlloc);
			mCurRingBuffer = buffer;
			mpCurRingData = pData;
			mlCurRingSize = lBlockSize;
			lOffset = 0;
		}

		cVulkanRingAlloc ret;
		ret.mBuffer = mCurRingBuffer;
		ret.mlOffset = lOffset;
		ret.mpData = mpCurRingData + lOffset;
		mlRingOffset = lOffset + alSize;
		return ret;
	}

	//-----------------------------------------------------------------------

	cVulkanRingAlloc cLowLevelGraphicsVulkan::AllocIndices(	const unsigned int *apIndices, int alCount,
															eVertexBufferDrawType *apDrawType, int *apIndexNum)
	{
		bool bQuad = *apDrawType == eVertexBufferDrawType_Quad;
		bool bLineLoop = *apDrawType == eVertexBufferDrawType_LineLoop;

		int lIndexNum = alCount;
		if(bQuad)						lIndexNum = (alCount/4)*6;
		if(bLineLoop && alCount > 0)	lIndexNum = alCount+1;
		*apIndexNum = lIndexNum;

		if(lIndexNum <= 0)
		{
			cVulkanRingAlloc empty = { VK_NULL_HANDLE, 0, NULL };
			return empty;
		}

		cVulkanRingAlloc ring = AllocRing(lIndexNum*sizeof(unsigned int), 4);
		unsigned int *pDest = (unsigned int*)ring.mpData;
		if(bQuad)
		{
			for(int i=0; i+3<alCount; i+=4)
			{
				*pDest++ = apIndices[i];	*pDest++ = apIndices[i+1];	*pDest++ = apIndices[i+2];
				*pDest++ = apIndices[i];	*pDest++ = apIndices[i+2];	*pDest++ = apIndices[i+3];
			}
			*apDrawType = eVertexBufferDrawType_Tri;
		}
		else
		{
			memcpy(pDest, apIndices, alCount*sizeof(unsigned int));
			if(bLineLoop)
			{
				pDest[alCount] = apIndices[0];
				*apDrawType = eVertexBufferDrawType_LineStrip;
			}
		}
		return ring;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::FullBarrier()
	{
		cVulkanDevice::AddFullBarrier(GetCommandBuffer());
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::EndRendering()
	{
		if(mbRenderingActive==false) return;

		//A query can not go on outside the rendering it started in
		if(mlActiveQuery >= 0)
		{
			vkCmdEndQuery(mCurrentCmd, mvQueryPool[mDevice.GetCurrentFrameIndex()], mlActiveQuery);
			mlActiveQuery = -1;
		}

		vkCmdEndRendering(mCurrentCmd);
		mbRenderingActive = false;
		FullBarrier();
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::FlushAndWait()
	{
		if(mDevice.IsFrameStarted()==false) return;

		EndRendering();
		mvFrameParts[mDevice.GetCurrentFrameIndex()] = -1;
		mCurrentCmd = mDevice.FlushFrame();

		//Extra ring blocks are destroyed by the flush, so always start over with the frame's own ring
		OnNewCommandBuffer();
		ResetRingForFrame();
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::UpdateRenderTarget()
	{
		if(mpFrameBuffer)
		{
			cVulkanFrameBuffer *pFrameBuffer = static_cast<cVulkanFrameBuffer*>(mpFrameBuffer);
			mRenderTarget.mlColorNum = pFrameBuffer->GetColorTargets(mRenderTarget.mvColorView, mRenderTarget.mvColorFormat);
			mRenderTarget.mDepthView = pFrameBuffer->GetDepthView();
			mRenderTarget.mStencilView = pFrameBuffer->GetStencilView();
			mRenderTarget.mDepthFormat = pFrameBuffer->GetDepthFormat();
			mRenderTarget.mStencilFormat = pFrameBuffer->GetStencilFormat();
			mRenderTarget.mvSize = pFrameBuffer->GetAttachmentMinSize();
		}
		else
		{
			mRenderTarget.mlColorNum = 1;
			mRenderTarget.mvColorView[0] = mBackBuffer.mColorView;
			mRenderTarget.mvColorFormat[0] = VK_FORMAT_R8G8B8A8_UNORM;
			mRenderTarget.mDepthView = mBackBuffer.mDepthView;
			mRenderTarget.mStencilView = mBackBuffer.mDepthView;
			mRenderTarget.mDepthFormat = mDepthStencilFormat;
			mRenderTarget.mStencilFormat = mDepthStencilFormat;
			mRenderTarget.mvSize = mBackBuffer.mvSize;
		}
	}

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::GetScissorRect(VkRect2D *apRect)
	{
		cVector2l vMin = 0;
		cVector2l vMax = mRenderTarget.mvSize;
		if(mbScissorActive)
		{
			vMin.x = cMath::Max(vMin.x, mvScissorPos.x);
			vMin.y = cMath::Max(vMin.y, mvScissorPos.y);
			vMax.x = cMath::Min(vMax.x, mvScissorPos.x + mvScissorSize.x);
			vMax.y = cMath::Min(vMax.y, mvScissorPos.y + mvScissorSize.y);
		}

		apRect->offset.x = vMin.x;
		apRect->offset.y = vMin.y;
		apRect->extent.width = cMath::Max(vMax.x - vMin.x, 0);
		apRect->extent.height = cMath::Max(vMax.y - vMin.y, 0);
		return apRect->extent.width > 0 && apRect->extent.height > 0;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::BeginRenderingIfNeeded()
	{
		if(mbRenderingActive) return;
		VkCommandBuffer cmd = GetCommandBuffer();

		UpdateRenderTarget();

		VkRenderingAttachmentInfo attachment = {};
		attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		attachment.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

		VkRenderingAttachmentInfo vColor[kMaxDrawColorBuffers];
		for(int i=0; i<mRenderTarget.mlColorNum; ++i)
		{
			vColor[i] = attachment;
			vColor[i].imageView = mRenderTarget.mvColorView[i];
		}

		VkRenderingAttachmentInfo depth = attachment;
		depth.imageView = mRenderTarget.mDepthView;
		VkRenderingAttachmentInfo stencil = attachment;
		stencil.imageView = mRenderTarget.mStencilView;

		VkRenderingInfo renderingInfo = {};
		renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
		renderingInfo.renderArea.extent.width = cMath::Max(mRenderTarget.mvSize.x, 1);
		renderingInfo.renderArea.extent.height = cMath::Max(mRenderTarget.mvSize.y, 1);
		renderingInfo.layerCount = 1;
		renderingInfo.colorAttachmentCount = mRenderTarget.mlColorNum;
		renderingInfo.pColorAttachments = mRenderTarget.mlColorNum ? vColor : NULL;
		renderingInfo.pDepthAttachment = mRenderTarget.mDepthView ? &depth : NULL;
		renderingInfo.pStencilAttachment = mRenderTarget.mStencilView ? &stencil : NULL;

		vkCmdBeginRendering(cmd, &renderingInfo);
		mbRenderingActive = true;

		//Viewport and scissor depend on the size
		mbDynamicStateDirty = true;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// FRAME BUFFER OPERATIONS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::ClearFrameBuffer(tClearFrameBufferFlag aFlags)
	{
		BeginRenderingIfNeeded();

		VkClearAttachment vClears[kMaxDrawColorBuffers+1];
		int lClearNum = 0;

		//Like glClear, the write masks are respected
		if(aFlags & eClearFrameBufferFlag_Color)
		{
			bool bAny = mvColorWrite[0] || mvColorWrite[1] || mvColorWrite[2] || mvColorWrite[3];
			bool bAll = mvColorWrite[0] && mvColorWrite[1] && mvColorWrite[2] && mvColorWrite[3];
			if(bAny && !bAll && mbClearMaskWarned==false)
			{
				Warning("Vulkan: clearing with a partial color write mask clears all channels\n");
				mbClearMaskWarned = true;
			}
			if(bAny)
			{
				for(int i=0; i<mRenderTarget.mlColorNum; ++i)
				{
					if(mRenderTarget.mvColorFormat[i] == VK_FORMAT_UNDEFINED) continue;
					VkClearAttachment& clear = vClears[lClearNum++];
					clear.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
					clear.colorAttachment = i;
					clear.clearValue.color.float32[0] = mClearColor.r;
					clear.clearValue.color.float32[1] = mClearColor.g;
					clear.clearValue.color.float32[2] = mClearColor.b;
					clear.clearValue.color.float32[3] = mClearColor.a;
				}
			}
		}

		VkImageAspectFlags depthAspect = 0;
		if((aFlags & eClearFrameBufferFlag_Depth) && mbDepthWrite && mRenderTarget.mDepthFormat != VK_FORMAT_UNDEFINED)
			depthAspect |= VK_IMAGE_ASPECT_DEPTH_BIT;
		if((aFlags & eClearFrameBufferFlag_Stencil) && (mlStencilWriteMask & 0xFF) && mRenderTarget.mStencilFormat != VK_FORMAT_UNDEFINED)
			depthAspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
		if(depthAspect)
		{
			VkClearAttachment& clear = vClears[lClearNum++];
			clear.aspectMask = depthAspect;
			clear.colorAttachment = 0;
			clear.clearValue.depthStencil.depth = mfClearDepth;
			clear.clearValue.depthStencil.stencil = (unsigned int)mlClearStencil;
		}
		if(lClearNum == 0) return;

		//Scissor limits clears, the viewport does not
		VkClearRect rect = {};
		if(GetScissorRect(&rect.rect)==false) return;
		rect.layerCount = 1;
		vkCmdClearAttachments(mCurrentCmd, lClearNum, vClears, 1, &rect);
		mbWorkRecorded = true;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetClearColor(const cColor& aCol){ mClearColor = aCol;}
	void cLowLevelGraphicsVulkan::SetClearDepth(float afDepth){ mfClearDepth = afDepth;}
	void cLowLevelGraphicsVulkan::SetClearStencil(int alVal){ mlClearStencil = alVal;}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::GetReadImage(VkImage *apImage, VkFormat *apFormat, int *apMip, int *apLayer, cVector2l *apSize)
	{
		*apImage = VK_NULL_HANDLE;
		*apMip = 0;
		*apLayer = 0;
		if(mpFrameBuffer)
		{
			cVulkanAttachment *pAttachment = static_cast<cVulkanFrameBuffer*>(mpFrameBuffer)->GetReadAttachment();
			if(pAttachment == NULL || pAttachment->mpTexture == NULL) return;
			cVulkanImage *pImage = pAttachment->mpTexture->GetImage(0);
			if(pImage == NULL) return;
			*apImage = pImage->mImage;
			*apFormat = pImage->mFormat;
			*apMip = pAttachment->mlMipLevel;
			*apLayer = pAttachment->mlLayer;
			*apSize = pAttachment->GetSize();
		}
		else
		{
			*apImage = mBackBuffer.mColorImage;
			*apFormat = VK_FORMAT_R8G8B8A8_UNORM;
			*apSize = mBackBuffer.mvSize;
		}
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::CopyFrameBufferToTexure(	iTexture* apTex, const cVector2l &avPos,
															const cVector2l &avSize, const cVector2l &avTexOffset)
	{
		if(apTex==NULL) return;

		cVector2l vSize = avSize;
		if(vSize.x <= 0) vSize.x = mvFrameBufferSize.x;
		if(vSize.y <= 0) vSize.y = mvFrameBufferSize.y;

		//Same numbers as OpenGL, the memory layout is the same
		cVector2l vPos = mvFrameBufferPos + avPos;
		vPos.y = (mvFrameBufferTotalSize.y - vSize.y)-vPos.y;

		cVector2l vTexPos = avTexOffset;
		vTexPos.y = (apTex->GetHeight() - vSize.y)-vTexPos.y;

		SetTexture(0, apTex);

		cVulkanTexture *pTex = static_cast<cVulkanTexture*>(apTex);
		cVulkanImage *pDst = pTex->GetImage(0);
		if(pDst == NULL || pTex->IsDepth()) return;

		VkImage srcImage;
		VkFormat srcFormat = VK_FORMAT_UNDEFINED;
		int lSrcMip, lSrcLayer;
		cVector2l vSrcSize;
		GetReadImage(&srcImage, &srcFormat, &lSrcMip, &lSrcLayer, &vSrcSize);
		if(srcImage == VK_NULL_HANDLE) return;

		//Clip to both images (OpenGL does the same)
		int sx = vPos.x, sy = vPos.y, dx = vTexPos.x, dy = vTexPos.y, w = vSize.x, h = vSize.y;
		if(sx < 0){ dx -= sx; w += sx; sx = 0;}
		if(sy < 0){ dy -= sy; h += sy; sy = 0;}
		if(dx < 0){ sx -= dx; w += dx; dx = 0;}
		if(dy < 0){ sy -= dy; h += dy; dy = 0;}
		w = cMath::Min(w, cMath::Min(vSrcSize.x - sx, apTex->GetWidth() - dx));
		h = cMath::Min(h, cMath::Min(vSrcSize.y - sy, apTex->GetHeight() - dy));
		if(w <= 0 || h <= 0) return;

		VkCommandBuffer cmd = GetCommandBuffer();
		EndRendering();

		if(srcFormat == pDst->mFormat)
		{
			VkImageCopy region = {};
			region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			region.srcSubresource.mipLevel = lSrcMip;
			region.srcSubresource.baseArrayLayer = lSrcLayer;
			region.srcSubresource.layerCount = 1;
			region.srcOffset.x = sx; region.srcOffset.y = sy;
			region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			region.dstSubresource.layerCount = 1;
			region.dstOffset.x = dx; region.dstOffset.y = dy;
			region.extent.width = w; region.extent.height = h; region.extent.depth = 1;
			vkCmdCopyImage(cmd, srcImage, VK_IMAGE_LAYOUT_GENERAL, pDst->mImage, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
		}
		else
		{
			VkImageBlit blit = {};
			blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			blit.srcSubresource.mipLevel = lSrcMip;
			blit.srcSubresource.baseArrayLayer = lSrcLayer;
			blit.srcSubresource.layerCount = 1;
			blit.srcOffsets[0].x = sx; blit.srcOffsets[0].y = sy; blit.srcOffsets[0].z = 0;
			blit.srcOffsets[1].x = sx + w; blit.srcOffsets[1].y = sy + h; blit.srcOffsets[1].z = 1;
			blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			blit.dstSubresource.layerCount = 1;
			blit.dstOffsets[0].x = dx; blit.dstOffsets[0].y = dy; blit.dstOffsets[0].z = 0;
			blit.dstOffsets[1].x = dx + w; blit.dstOffsets[1].y = dy + h; blit.dstOffsets[1].z = 1;
			vkCmdBlitImage(cmd, srcImage, VK_IMAGE_LAYOUT_GENERAL, pDst->mImage, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_NEAREST);
		}

		FullBarrier();
	}

	//-----------------------------------------------------------------------

	cBitmap* cLowLevelGraphicsVulkan::CopyFrameBufferToBitmap(const cVector2l &avScreenPos, const cVector2l &avScreenSize)
	{
		cVector2l vSize = avScreenSize;
		if(vSize.x <= 0) vSize.x = mvFrameBufferSize.x;
		if(vSize.y <= 0) vSize.y = mvFrameBufferSize.y;

		cVector2l vPos = mvFrameBufferPos + avScreenPos;
		vPos.y = (mvFrameBufferTotalSize.y - vSize.y)-vPos.y;

		ePixelFormat pixelFormat = ePixelFormat_RGBA;
		if(mpFrameBuffer)
		{
			iFrameBufferAttachment *pColorBuffer = mpFrameBuffer->GetColorBuffer(0);
			if(pColorBuffer && pColorBuffer->GetFrameBufferAttachmentType() == eFrameBufferAttachment_Texture)
				pixelFormat = static_cast<iTexture*>(pColorBuffer)->GetPixelFormat();
		}

		cBitmap *pBitmap = hplNew(cBitmap, () );
		pBitmap->CreateData(cVector3l(vSize.x, vSize.y,1),pixelFormat,0,0);
		unsigned char *pDest = pBitmap->GetData(0,0)->mpData;
		int lDestBpp = GetBytesPerPixel(pixelFormat);
		memset(pDest, 0, (size_t)vSize.x * vSize.y * lDestBpp);

		VkImage srcImage;
		VkFormat srcFormat = VK_FORMAT_UNDEFINED;
		int lSrcMip, lSrcLayer;
		cVector2l vSrcSize;
		GetReadImage(&srcImage, &srcFormat, &lSrcMip, &lSrcLayer, &vSrcSize);
		if(srcImage == VK_NULL_HANDLE) return pBitmap;
		if(srcFormat != VK_FORMAT_R8G8B8A8_UNORM && srcFormat != VK_FORMAT_B8G8R8A8_UNORM)
		{
			Warning("Vulkan: reading back frame buffer format %d is not supported\n", srcFormat);
			return pBitmap;
		}

		int lX0 = cMath::Max(vPos.x, 0), lY0 = cMath::Max(vPos.y, 0);
		int lX1 = cMath::Min(vPos.x + vSize.x, vSrcSize.x), lY1 = cMath::Min(vPos.y + vSize.y, vSrcSize.y);
		if(lX1 <= lX0 || lY1 <= lY0) return pBitmap;
		int lW = lX1 - lX0, lH = lY1 - lY0;

		std::vector<unsigned char> vData;
		if(ReadImage(srcImage, lSrcMip, lSrcLayer, cVector2l(lX0, lY0), cVector2l(lW, lH), vData)==false) return pBitmap;

		bool bSrcBGR = srcFormat == VK_FORMAT_B8G8R8A8_UNORM;
		bool bDstBGR = pixelFormat == ePixelFormat_BGR || pixelFormat == ePixelFormat_BGRA;
		for(int y=0; y<lH; ++y)
		for(int x=0; x<lW; ++x)
		{
			const unsigned char *pPixel = &vData[((size_t)y*lW + x)*4];
			unsigned char vRGBA[4] = { pPixel[0], pPixel[1], pPixel[2], pPixel[3] };
			if(bSrcBGR != bDstBGR){ unsigned char t = vRGBA[0]; vRGBA[0] = vRGBA[2]; vRGBA[2] = t;}

			int lDX = lX0 - vPos.x + x;
			int lDY = lY0 - vPos.y + y;
			unsigned char *pOut = pDest + ((size_t)lDY*vSize.x + lDX)*lDestBpp;
			for(int c=0; c<lDestBpp && c<4; ++c) pOut[c] = vRGBA[c];
		}

		return pBitmap;
	}

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::ReadImage(VkImage aImage, int alMip, int alLayer, const cVector2l& avPos, const cVector2l& avSize,
											std::vector<unsigned char>& avData)
	{
		avData.resize((size_t)avSize.x * avSize.y * 4);

		VkBuffer buffer;
		void *pAlloc, *pData;
		if(mDevice.CreateMappedBuffer(avData.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, &buffer, &pAlloc, &pData)==false) return false;

		VkCommandBuffer cmd = GetCommandBuffer();
		EndRendering();

		VkBufferImageCopy region = {};
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.mipLevel = alMip;
		region.imageSubresource.baseArrayLayer = alLayer;
		region.imageSubresource.layerCount = 1;
		region.imageOffset.x = avPos.x;
		region.imageOffset.y = avPos.y;
		region.imageExtent.width = avSize.x;
		region.imageExtent.height = avSize.y;
		region.imageExtent.depth = 1;
		vkCmdCopyImageToBuffer(cmd, aImage, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &region);
		FullBarrier();
		FlushAndWait();

		memcpy(&avData[0], pData, avData.size());
		mDevice.DestroyBuffer(buffer, pAlloc);
		return true;
	}

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::ReadBackBuffer(std::vector<unsigned char>& avPixels)
	{
		return ReadImage(mBackBuffer.mColorImage, 0, 0, 0, mBackBuffer.mvSize, avPixels);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::WaitAndFinishRendering()
	{
		if(mDevice.IsFrameStarted()) FlushAndWait();
		else mDevice.WaitIdle();
	}

	void cLowLevelGraphicsVulkan::FlushRendering()
	{
		//Lets the GPU start on what is recorded so far. Ignored if there is nothing new, the engine calls this often
		if(mDevice.IsFrameStarted()==false || mbWorkRecorded==false) return;

		EndRendering();
		WriteFramePartTimer(true);
		mCurrentCmd = mDevice.SubmitFramePart();
		OnNewCommandBuffer();
		WriteFramePartTimer(false);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SwapBuffers()
	{
		GetCommandBuffer();
		EndRendering();
		WriteFrameTimer(eVulkanFrameTimer_AntiAliasingStart);	//Only written if it was not used in this frame
		WriteFrameTimer(eVulkanFrameTimer_AntiAliasingEnd);
		WriteFrameTimer(eVulkanFrameTimer_End);

		//Everything in a submit waits for the image of the screen, so only the copy to it can be in that one
		FlushRendering();
		VkCommandBuffer cmd = mCurrentCmd;

		if(mSurface)
		{
			cVulkanFrame *pFrame = mDevice.GetCurrentFrame();
			const double fAcquireTime = GetTimeInMs();
			const bool bAcquired = mSwapChain.Acquire(pFrame->mImageAvailable);
			mvFrameCpuTimes[eVulkanFrameWait_Present] += GetTimeInMs() - fAcquireTime;
			if(bAcquired)
			{
				VkImage swapImage = mSwapChain.GetImage();
				cVulkanDevice::TransitionImage(	cmd, swapImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
												VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
												VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

				//The back buffer has the OpenGL row order (bottom row first), flip it
				VkImageBlit blit = {};
				blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				blit.srcSubresource.layerCount = 1;
				blit.srcOffsets[0].x = 0; blit.srcOffsets[0].y = mBackBuffer.mvSize.y; blit.srcOffsets[0].z = 0;
				blit.srcOffsets[1].x = mBackBuffer.mvSize.x; blit.srcOffsets[1].y = 0; blit.srcOffsets[1].z = 1;
				blit.dstSubresource = blit.srcSubresource;
				blit.dstOffsets[1].x = mSwapChain.GetWidth(); blit.dstOffsets[1].y = mSwapChain.GetHeight(); blit.dstOffsets[1].z = 1;
				VkFilter filter = (mSwapChain.GetWidth()==mBackBuffer.mvSize.x && mSwapChain.GetHeight()==mBackBuffer.mvSize.y) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
				vkCmdBlitImage(cmd, mBackBuffer.mColorImage, VK_IMAGE_LAYOUT_GENERAL, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);

				cVulkanDevice::TransitionImage(	cmd, swapImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
												VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
												VK_PIPELINE_STAGE_2_NONE, 0);
				mSwapChain.SetImageLayout(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

				mDevice.EndFrame(pFrame->mImageAvailable, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, mSwapChain.GetPresentSemaphore());
				const double fPresentTime = GetTimeInMs();
				mSwapChain.Present();
				mvFrameCpuTimes[eVulkanFrameWait_Present] += GetTimeInMs() - fPresentTime;
				AddFrameTimes();
				return;
			}
		}

		mDevice.EndFrame();
		AddFrameTimes();
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetCurrentFrameBuffer(iFrameBuffer* apFrameBuffer, const cVector2l &avPos, const cVector2l& avSize)
	{
		//Always rebound, like the OpenGL backend
		EndRendering();

		iFrameBuffer *pPrevFrameBuffer = mpFrameBuffer;
		mpFrameBuffer = apFrameBuffer;

		//Post tasks like generating mipmaps
		if(pPrevFrameBuffer) pPrevFrameBuffer->PostBindUpdate();

		if(mpFrameBuffer)	mvFrameBufferTotalSize = mpFrameBuffer->GetSize();
		else				mvFrameBufferTotalSize = mvScreenSize;

		cVector2l vFrameBufferSize = avSize;
		if(vFrameBufferSize.x <0 || vFrameBufferSize.y<0) vFrameBufferSize = mvFrameBufferTotalSize;

		mvFrameBufferSize = vFrameBufferSize;
		mvFrameBufferPos = avPos;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetFrameBufferDrawTargets(int *apTargets, int alNumOfTargets)
	{
		if(mpFrameBuffer==NULL) return;
		EndRendering();
		static_cast<cVulkanFrameBuffer*>(mpFrameBuffer)->SetDrawTargets(apTargets, alNumOfTargets);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// RENDER STATE
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetColorWriteActive(bool abR,bool abG,bool abB,bool abA)
	{
		mvColorWrite[0] = abR; mvColorWrite[1] = abG; mvColorWrite[2] = abB; mvColorWrite[3] = abA;
	}

	void cLowLevelGraphicsVulkan::SetDepthWriteActive(bool abX){ mbDepthWrite = abX; mbDynamicStateDirty = true;}
	void cLowLevelGraphicsVulkan::SetCullActive(bool abX){ mbCullActive = abX; mbDynamicStateDirty = true;}
	void cLowLevelGraphicsVulkan::SetCullMode(eCullMode aMode){ mCullMode = aMode; mbDynamicStateDirty = true;}
	void cLowLevelGraphicsVulkan::SetDepthTestActive(bool abX){ mbDepthTestActive = abX; mbDynamicStateDirty = true;}
	void cLowLevelGraphicsVulkan::SetDepthTestFunc(eDepthTestFunc aFunc){ mDepthTestFunc = aFunc; mbDynamicStateDirty = true;}
	void cLowLevelGraphicsVulkan::SetAlphaTestActive(bool abX){ mbAlphaTestActive = abX;}

	void cLowLevelGraphicsVulkan::SetAlphaTestFunc(eAlphaTestFunc aFunc,float afRef)
	{
		mAlphaTestFunc = aFunc;
		mfAlphaTestFuncRef = afRef;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetStencilActive(bool abX){ mbStencilActive = abX; mbDynamicStateDirty = true;}
	void cLowLevelGraphicsVulkan::SetStencilWriteMask(unsigned int alMask){ mlStencilWriteMask = alMask; mbDynamicStateDirty = true;}

	void cLowLevelGraphicsVulkan::SetStencil(	eStencilFunc aFunc,int alRef, unsigned int aMask,
												eStencilOp aFailOp,eStencilOp aZFailOp,eStencilOp aZPassOp)
	{
		//One sided, the same for both faces
		for(int i=0; i<2; ++i)
		{
			mvStencilFunc[i] = aFunc;
			mvStencilFailOp[i] = aFailOp;
			mvStencilZFailOp[i] = aZFailOp;
			mvStencilZPassOp[i] = aZPassOp;
		}
		mlStencilRef = alRef;
		mlStencilMask = aMask;
		mbDynamicStateDirty = true;
	}

	void cLowLevelGraphicsVulkan::SetStencilTwoSide(eStencilFunc aFrontFunc,eStencilFunc aBackFunc,
													int alRef, unsigned int aMask,
													eStencilOp aFrontFailOp,eStencilOp aFrontZFailOp,eStencilOp aFrontZPassOp,
													eStencilOp aBackFailOp,eStencilOp aBackZFailOp,eStencilOp aBackZPassOp)
	{
		mvStencilFunc[0] = aFrontFunc;
		mvStencilFailOp[0] = aFrontFailOp;
		mvStencilZFailOp[0] = aFrontZFailOp;
		mvStencilZPassOp[0] = aFrontZPassOp;
		mvStencilFunc[1] = aBackFunc;
		mvStencilFailOp[1] = aBackFailOp;
		mvStencilZFailOp[1] = aBackZFailOp;
		mvStencilZPassOp[1] = aBackZPassOp;
		mlStencilRef = alRef;
		mlStencilMask = aMask;
		mbDynamicStateDirty = true;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetScissorActive(bool abX){ mbScissorActive = abX; mbDynamicStateDirty = true;}

	void cLowLevelGraphicsVulkan::SetScissorRect(const cVector2l& avPos, const cVector2l& avSize)
	{
		//Converted with the frame buffer size of now, like glScissor
		cVector2l vFrameBufferSize;
		if(mpFrameBuffer)	vFrameBufferSize = mpFrameBuffer->GetSize();
		else				vFrameBufferSize = mvScreenSize;

		mvScissorPos = cVector2l(avPos.x, (vFrameBufferSize.y - avPos.y)-avSize.y);
		mvScissorSize = avSize;
		mbDynamicStateDirty = true;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetClipPlane(int alIdx, const cPlanef& aPlane)
	{
		if(alIdx < 0 || alIdx >= kMaxClipPlanes) return;
		mvClipPlanes[alIdx] = aPlane;

		//Like glClipPlane, stored in eye space with the model view matrix of now
		cMatrixf mtxInv = cMath::MatrixInverse(mvMatrixStack[eMatrix_ModelView].back());
		float vP[4] = { aPlane.a, aPlane.b, aPlane.c, aPlane.d };
		float vE[4];
		for(int j=0; j<4; ++j)
		{
			vE[j] = 0;
			for(int i=0; i<4; ++i) vE[j] += vP[i] * mtxInv.m[i][j];
		}
		mvClipPlanesEye[alIdx] = cPlanef(vE[0], vE[1], vE[2], vE[3]);
	}

	cPlanef cLowLevelGraphicsVulkan::GetClipPlane(int alIdx)
	{
		return mvClipPlanes[alIdx];
	}

	void cLowLevelGraphicsVulkan::SetClipPlaneActive(int alIdx, bool abX)
	{
		if(alIdx < 0 || alIdx >= kMaxClipPlanes) return;
		mvClipPlaneActive[alIdx] = abX;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetColor(const cColor &aColor){ mCurrentColor = aColor;}
	void cLowLevelGraphicsVulkan::SetBlendActive(bool abX){ mbBlendActive = abX;}

	void cLowLevelGraphicsVulkan::SetBlendFunc(eBlendFunc aSrcFactor, eBlendFunc aDestFactor)
	{
		mvBlendFunc[0] = aSrcFactor;
		mvBlendFunc[1] = aDestFactor;
		mvBlendFunc[2] = aSrcFactor;
		mvBlendFunc[3] = aDestFactor;
	}

	void cLowLevelGraphicsVulkan::SetBlendFuncSeparate(	eBlendFunc aSrcFactorColor, eBlendFunc aDestFactorColor,
														eBlendFunc aSrcFactorAlpha, eBlendFunc aDestFactorAlpha)
	{
		mvBlendFunc[0] = aSrcFactorColor;
		mvBlendFunc[1] = aDestFactorColor;
		mvBlendFunc[2] = aSrcFactorAlpha;
		mvBlendFunc[3] = aDestFactorAlpha;
	}

	void cLowLevelGraphicsVulkan::SetPolygonOffsetActive(bool abX){ mbPolygonOffsetActive = abX; mbDynamicStateDirty = true;}

	void cLowLevelGraphicsVulkan::SetPolygonOffset(float afBias,float afSlopeScaleBias)
	{
		mfPolygonOffsetBias = afBias;
		mfPolygonOffsetSlope = afSlopeScaleBias;
		mbDynamicStateDirty = true;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// MATRIX
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::PushMatrix(eMatrix aMtxType)
	{
		cMatrixf mtx = mvMatrixStack[aMtxType].back();
		mvMatrixStack[aMtxType].push_back(mtx);
	}

	void cLowLevelGraphicsVulkan::PopMatrix(eMatrix aMtxType)
	{
		if(mvMatrixStack[aMtxType].size() > 1) mvMatrixStack[aMtxType].pop_back();
	}

	void cLowLevelGraphicsVulkan::SetIdentityMatrix(eMatrix aMtxType)
	{
		mvMatrixStack[aMtxType].back() = cMatrixf::Identity;
	}

	void cLowLevelGraphicsVulkan::SetMatrix(eMatrix aMtxType, const cMatrixf& a_mtxA)
	{
		mvMatrixStack[aMtxType].back() = a_mtxA;
	}

	//glOrtho as a matrix (same layout as cMatrixf, rows first)
	static cMatrixf GetOrthoMatrix(float l, float r, float b, float t, float n, float f)
	{
		return cMatrixf(	2.0f/(r-l),	0,			0,				-(r+l)/(r-l),
							0,			2.0f/(t-b),	0,				-(t+b)/(t-b),
							0,			0,			-2.0f/(f-n),	-(f+n)/(f-n),
							0,			0,			0,				1);
	}

	void cLowLevelGraphicsVulkan::SetOrthoProjection(const cVector2f& avSize, float afMin, float afMax)
	{
		mvMatrixStack[eMatrix_Projection].back() = GetOrthoMatrix(0, avSize.x, avSize.y, 0, afMin, afMax);
	}

	void cLowLevelGraphicsVulkan::SetOrthoProjection(const cVector3f& avMin, const cVector3f& avMax)
	{
		mvMatrixStack[eMatrix_Projection].back() = GetOrthoMatrix(avMin.x, avMax.x, avMax.y, avMin.y, avMin.z, avMax.z);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// TEXTURE OPERATIONS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetTexture(unsigned int alUnit,iTexture* apTex)
	{
		if(alUnit >= kMaxTextureUnits) return;
		mvCurrentTexture[alUnit] = apTex;
	}

	void cLowLevelGraphicsVulkan::SetActiveTextureUnit(unsigned int alUnit)
	{
	}

	void cLowLevelGraphicsVulkan::SetTextureEnv(eTextureParam aParam, int alVal)
	{
		//Fixed function combiners are not used by the engine, textures are always modulated
	}

	void cLowLevelGraphicsVulkan::SetTextureConstantColor(const cColor &aColor)
	{
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// DRAWING
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetCurrentProgram(cVulkanProgram *apProgram)
	{
		mpCurrentProgram = apProgram;
	}

	//-----------------------------------------------------------------------

	cVulkanProgram* cLowLevelGraphicsVulkan::GetFixedFunctionProgram()
	{
		//Key: texture type + 1 of units 0-4, 3 bits each
		unsigned int lKey = 0;
		for(int i=0; i<5; ++i)
		{
			if(mvCurrentTexture[i]) lKey |= (unsigned int)(mvCurrentTexture[i]->GetType()+1) << (i*3);
		}

		tVulkanProgramMapIt it = m_mapFixedFunctionPrograms.find(lKey);
		if(it != m_mapFixedFunctionPrograms.end()) return it->second;

		////////////////////////////////
		// Old style GLSL, run through the same translator as the game shaders
		tString sVtx = "void main()\n{\n\tgl_Position = ftransform();\n\tgl_FrontColor = gl_Color;\n";
		tString sFrag;
		tString sFragBody = "void main()\n{\n\tvec4 vColor = gl_Color;\n";
		for(int i=0; i<5; ++i)
		{
			unsigned int lType = (lKey >> (i*3)) & 7;
			if(lType == 0) continue;
			eTextureType type = (eTextureType)(lType-1);

			tString sUnit = cString::ToString(i);
			if(i==0)	sVtx += "\tgl_TexCoord[0] = gl_TextureMatrix[0] * gl_MultiTexCoord0;\n";
			else		sVtx += "\tgl_TexCoord[" + sUnit + "] = gl_MultiTexCoord" + sUnit + ";\n";

			tString sSampler, sFunc, sSwizzle;
			switch(type)
			{
			case eTextureType_1D:		sSampler = "sampler1D";		sFunc = "texture1D";		sSwizzle = "x"; break;
			case eTextureType_2D:		sSampler = "sampler2D";		sFunc = "texture2D";		sSwizzle = "xy"; break;
			case eTextureType_Rect:		sSampler = "sampler2DRect";	sFunc = "texture2DRect";	sSwizzle = "xy"; break;
			case eTextureType_CubeMap:	sSampler = "samplerCube";	sFunc = "textureCube";		sSwizzle = "xyz"; break;
			case eTextureType_3D:		sSampler = "sampler3D";		sFunc = "texture3D";		sSwizzle = "xyz"; break;
			default: continue;
			}
			sFrag += "uniform " + sSampler + " hplTex" + sUnit + ";\n";
			sFragBody += "\tvColor *= " + sFunc + "(hplTex" + sUnit + ", gl_TexCoord[" + sUnit + "]." + sSwizzle + ");\n";
		}
		sVtx += "}\n";
		sFrag += sFragBody + "\tgl_FragColor = vColor;\n}\n";

		tString sName = "VulkanFixedFunction" + cString::ToString((int)lKey);
		cVulkanShader *pVtx = hplNew(cVulkanShader, (sName + "_vtx", eGpuShaderType_Vertex, this));
		cVulkanShader *pFrag = hplNew(cVulkanShader, (sName + "_frag", eGpuShaderType_Fragment, this));
		mvFixedFunctionShaders.push_back(pVtx);
		mvFixedFunctionShaders.push_back(pFrag);

		cVulkanProgram *pProgram = hplNew(cVulkanProgram, (sName, this));
		m_mapFixedFunctionPrograms[lKey] = pProgram;

		if(pVtx->CreateFromString(sVtx.c_str())==false || pFrag->CreateFromString(sFrag.c_str())==false)
		{
			Error("Could not create the Vulkan fixed function program %d\n", lKey);
			return pProgram;
		}

		pProgram->SetShader(eGpuShaderType_Vertex, pVtx);
		pProgram->SetShader(eGpuShaderType_Fragment, pFrag);
		if(pProgram->Link()==false)
		{
			Error("Could not link the Vulkan fixed function program %d\n", lKey);
			return pProgram;
		}

		cVulkanProgram *pPrevProgram = mpCurrentProgram;
		for(int i=0; i<5; ++i)
		{
			if((lKey >> (i*3)) & 7) pProgram->SetSamplerToUnit("hplTex" + cString::ToString(i), i);
		}
		mpCurrentProgram = pPrevProgram;

		return pProgram;
	}

	//-----------------------------------------------------------------------

	VkPipeline cLowLevelGraphicsVulkan::GetPipeline(const cVulkanPipelineKey& aKey, cVulkanProgram *apProgram)
	{
		//Most draws use the same pipeline as the one before
		if(mLastPipeline != VK_NULL_HANDLE && memcmp(&aKey, &mLastPipelineKey, sizeof(aKey))==0) return mLastPipeline;
		mLastPipelineKey = aKey;

		tVulkanPipelineMapIt it = m_mapPipelines.find(aKey);
		if(it != m_mapPipelines.end())
		{
			mLastPipeline = it->second;
			return mLastPipeline;
		}

		////////////////////////////////
		// Shaders
		VkPipelineShaderStageCreateInfo vStages[2];
		int lStageNum = 0;
		for(int i=0; i<2; ++i)
		{
			VkShaderModule module = apProgram->GetModule((eGpuShaderType)i);
			if(module == VK_NULL_HANDLE) continue;
			VkPipelineShaderStageCreateInfo stage = {};
			stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stage.stage = i == eGpuShaderType_Vertex ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
			stage.module = module;
			stage.pName = "main";
			vStages[lStageNum++] = stage;
		}

		////////////////////////////////
		// Vertex input, one binding per attribute
		VkVertexInputBindingDescription vBindings[kVulkanAttrib_Count];
		VkVertexInputAttributeDescription vAttributes[kVulkanAttrib_Count];
		int lAttribNum = 0;
		for(int i=0; i<kVulkanAttrib_Count; ++i)
		{
			if(aKey.mlVertexFormat[i] == VK_FORMAT_UNDEFINED) continue;
			vBindings[lAttribNum].binding = i;
			vBindings[lAttribNum].stride = aKey.mlVertexStride[i];
			vBindings[lAttribNum].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			vAttributes[lAttribNum].location = i;
			vAttributes[lAttribNum].binding = i;
			vAttributes[lAttribNum].format = (VkFormat)aKey.mlVertexFormat[i];
			vAttributes[lAttribNum].offset = 0;
			++lAttribNum;
		}

		VkPipelineVertexInputStateCreateInfo vertexInput = {};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		vertexInput.vertexBindingDescriptionCount = lAttribNum;
		vertexInput.pVertexBindingDescriptions = vBindings;
		vertexInput.vertexAttributeDescriptionCount = lAttribNum;
		vertexInput.pVertexAttributeDescriptions = vAttributes;

		VkPipelineInputAssemblyStateCreateInfo inputAssembly = {};
		inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		inputAssembly.topology = (VkPrimitiveTopology)aKey.mlTopology;

		VkPipelineViewportStateCreateInfo viewport = {};
		viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		viewport.viewportCount = 1;
		viewport.scissorCount = 1;

		VkPipelineRasterizationStateCreateInfo raster = {};
		raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		raster.polygonMode = VK_POLYGON_MODE_FILL;
		raster.lineWidth = 1.0f;

		VkPipelineMultisampleStateCreateInfo multisample = {};
		multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo depthStencil = {};
		depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

		VkPipelineColorBlendAttachmentState vBlend[kMaxDrawColorBuffers];
		for(int i=0; i<aKey.mlColorFormatNum; ++i)
		{
			VkPipelineColorBlendAttachmentState blend = {};
			blend.blendEnable = aKey.mlBlendActive ? VK_TRUE : VK_FALSE;
			blend.srcColorBlendFactor = (VkBlendFactor)aKey.mlBlendFunc[0];
			blend.dstColorBlendFactor = (VkBlendFactor)aKey.mlBlendFunc[1];
			blend.colorBlendOp = VK_BLEND_OP_ADD;
			blend.srcAlphaBlendFactor = (VkBlendFactor)aKey.mlBlendFunc[2];
			blend.dstAlphaBlendFactor = (VkBlendFactor)aKey.mlBlendFunc[3];
			blend.alphaBlendOp = VK_BLEND_OP_ADD;
			blend.colorWriteMask = aKey.mlColorWriteMask;
			vBlend[i] = blend;
		}
		VkPipelineColorBlendStateCreateInfo colorBlend = {};
		colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		colorBlend.attachmentCount = aKey.mlColorFormatNum;
		colorBlend.pAttachments = vBlend;

		VkDynamicState vDynamic[] = {
			VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
			VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
			VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
			VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP,
			VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
			VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE };
		VkPipelineDynamicStateCreateInfo dynamic = {};
		dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamic.dynamicStateCount = sizeof(vDynamic)/sizeof(vDynamic[0]);
		dynamic.pDynamicStates = vDynamic;

		VkFormat vColorFormats[kMaxDrawColorBuffers];
		for(int i=0; i<aKey.mlColorFormatNum; ++i) vColorFormats[i] = (VkFormat)aKey.mlColorFormat[i];
		VkPipelineRenderingCreateInfo rendering = {};
		rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
		rendering.colorAttachmentCount = aKey.mlColorFormatNum;
		rendering.pColorAttachmentFormats = vColorFormats;
		rendering.depthAttachmentFormat = (VkFormat)aKey.mlDepthFormat;
		rendering.stencilAttachmentFormat = (VkFormat)aKey.mlStencilFormat;

		VkGraphicsPipelineCreateInfo pipelineInfo = {};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pipelineInfo.pNext = &rendering;
		pipelineInfo.stageCount = lStageNum;
		pipelineInfo.pStages = vStages;
		pipelineInfo.pVertexInputState = &vertexInput;
		pipelineInfo.pInputAssemblyState = &inputAssembly;
		pipelineInfo.pViewportState = &viewport;
		pipelineInfo.pRasterizationState = &raster;
		pipelineInfo.pMultisampleState = &multisample;
		pipelineInfo.pDepthStencilState = &depthStencil;
		pipelineInfo.pColorBlendState = &colorBlend;
		pipelineInfo.pDynamicState = &dynamic;
		pipelineInfo.layout = mPipelineLayout;

		VkPipeline pipeline = VK_NULL_HANDLE;
		VkResult result = vkCreateGraphicsPipelines(mDevice.GetDevice(), mPipelineCache, 1, &pipelineInfo, NULL, &pipeline);
		if(result != VK_SUCCESS)
		{
			Error("Could not create Vulkan pipeline for program '%s' (error %d)\n", apProgram->GetName().c_str(), result);
			pipeline = VK_NULL_HANDLE;
		}
		m_mapPipelines[aKey] = pipeline;
		mLastPipeline = pipeline;
		return pipeline;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::SetDynamicState(VkCommandBuffer aCmd)
	{
		if(mbDynamicStateDirty==false) return;
		mbDynamicStateDirty = false;

		//Viewport, same numbers as glViewport (memory rows are the same as in OpenGL)
		VkViewport viewport;
		viewport.x = (float)mvFrameBufferPos.x;
		viewport.y = (float)((mvFrameBufferTotalSize.y - mvFrameBufferSize.y) - mvFrameBufferPos.y);
		viewport.width = (float)mvFrameBufferSize.x;
		viewport.height = (float)mvFrameBufferSize.y;
		viewport.minDepth = 0.0f;
		viewport.maxDepth = 1.0f;
		vkCmdSetViewport(aCmd, 0, 1, &viewport);

		VkRect2D scissor;
		GetScissorRect(&scissor);	//May be empty, then nothing is drawn
		vkCmdSetScissor(aCmd, 0, 1, &scissor);

		//The rows in memory are the same as in OpenGL, but Vulkan counts the winding with y going down, so it is the opposite
		vkCmdSetCullMode(aCmd, mbCullActive ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
		vkCmdSetFrontFace(aCmd, mCullMode == eCullMode_Clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);

		vkCmdSetDepthTestEnable(aCmd, mbDepthTestActive ? VK_TRUE : VK_FALSE);
		vkCmdSetDepthWriteEnable(aCmd, mbDepthWrite ? VK_TRUE : VK_FALSE);
		vkCmdSetDepthCompareOp(aCmd, GetVulkanCompareOp(mDepthTestFunc));

		vkCmdSetStencilTestEnable(aCmd, mbStencilActive ? VK_TRUE : VK_FALSE);
		vkCmdSetStencilOp(aCmd, VK_STENCIL_FACE_FRONT_BIT, GetVulkanStencilOp(mvStencilFailOp[0]), GetVulkanStencilOp(mvStencilZPassOp[0]),
							GetVulkanStencilOp(mvStencilZFailOp[0]), GetVulkanCompareOp(mvStencilFunc[0]));
		vkCmdSetStencilOp(aCmd, VK_STENCIL_FACE_BACK_BIT, GetVulkanStencilOp(mvStencilFailOp[1]), GetVulkanStencilOp(mvStencilZPassOp[1]),
							GetVulkanStencilOp(mvStencilZFailOp[1]), GetVulkanCompareOp(mvStencilFunc[1]));
		vkCmdSetStencilCompareMask(aCmd, VK_STENCIL_FACE_FRONT_AND_BACK, mlStencilMask);
		vkCmdSetStencilWriteMask(aCmd, VK_STENCIL_FACE_FRONT_AND_BACK, mlStencilWriteMask);
		vkCmdSetStencilReference(aCmd, VK_STENCIL_FACE_FRONT_AND_BACK, (unsigned int)mlStencilRef);

		vkCmdSetDepthBiasEnable(aCmd, mbPolygonOffsetActive ? VK_TRUE : VK_FALSE);
		vkCmdSetDepthBias(aCmd, mfPolygonOffsetBias, 0.0f, mfPolygonOffsetSlope);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::WriteBuiltins(cVulkanProgram *apProgram, eGpuShaderType aStage, unsigned char *apData)
	{
		const cVulkanShaderTranslation *pTrans = apProgram->GetTranslation(aStage);
		if(pTrans == NULL) return;

		const cMatrixf& mtxModelView = mvMatrixStack[eMatrix_ModelView].back();
		const cMatrixf& mtxProj = mvMatrixStack[eMatrix_Projection].back();

		int lOffset = pTrans->GetBuiltinOffset(eVulkanBuiltin_ModelViewMatrix);
		if(lOffset >= 0) memcpy(apData + lOffset, mtxModelView.v, 64);

		lOffset = pTrans->GetBuiltinOffset(eVulkanBuiltin_ProjectionMatrix);
		if(lOffset >= 0) memcpy(apData + lOffset, mtxProj.v, 64);

		lOffset = pTrans->GetBuiltinOffset(eVulkanBuiltin_ModelViewProjectionMatrix);
		if(lOffset >= 0)
		{
			cMatrixf mtxMVP = cMath::MatrixMul(mtxProj, mtxModelView);
			memcpy(apData + lOffset, mtxMVP.v, 64);
		}

		lOffset = pTrans->GetBuiltinOffset(eVulkanBuiltin_NormalMatrix);
		if(lOffset >= 0)
		{
			//transpose(inverse(mat3(modelview))), rows padded to vec4
			cMatrixf mtxInv = cMath::MatrixInverse(mtxModelView);
			float *pRows = (float*)(apData + lOffset);
			for(int r=0; r<3; ++r)
			{
				for(int c=0; c<3; ++c) pRows[r*4 + c] = mtxInv.m[c][r];
				pRows[r*4 + 3] = 0;
			}
		}

		lOffset = pTrans->GetBuiltinOffset(eVulkanBuiltin_TextureMatrix);
		if(lOffset >= 0) memcpy(apData + lOffset, mvMatrixStack[eMatrix_Texture].back().v, 64);

		lOffset = pTrans->GetBuiltinOffset(eVulkanBuiltin_ClipPlanes);
		if(lOffset >= 0)
		{
			float *pPlanes = (float*)(apData + lOffset);
			for(int i=0; i<4; ++i)
			{
				pPlanes[i*4+0] = mvClipPlanesEye[i].a;
				pPlanes[i*4+1] = mvClipPlanesEye[i].b;
				pPlanes[i*4+2] = mvClipPlanesEye[i].c;
				pPlanes[i*4+3] = mvClipPlanesEye[i].d;
			}
		}

		lOffset = pTrans->GetBuiltinOffset(eVulkanBuiltin_ClipEnable);
		if(lOffset >= 0)
		{
			float *pEnable = (float*)(apData + lOffset);
			for(int i=0; i<4; ++i) pEnable[i] = mvClipPlaneActive[i] ? 1.0f : 0.0f;
		}

		lOffset = pTrans->GetBuiltinOffset(eVulkanBuiltin_AlphaTest);
		if(lOffset >= 0)
		{
			float *pAlpha = (float*)(apData + lOffset);
			pAlpha[0] = mbAlphaTestActive ? 1.0f : 0.0f;
			pAlpha[1] = (float)mAlphaTestFunc;
			pAlpha[2] = mfAlphaTestFuncRef;
			pAlpha[3] = mbBlendActive ? 1.0f : 0.0f;
		}
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::PushDescriptors(VkCommandBuffer aCmd, cVulkanProgram *apProgram, const cVulkanRingAlloc* apUniforms, const int *apUniformSizes)
	{
		VkWriteDescriptorSet vWrites[2 + kVulkanMaxFragmentSamplers + kVulkanMaxVertexSamplers];
		VkDescriptorBufferInfo vBufferInfos[2];
		VkDescriptorImageInfo vImageInfos[kVulkanMaxFragmentSamplers + kVulkanMaxVertexSamplers];
		int lWriteNum = 0;
		int lImageNum = 0;

		for(int stage=0; stage<2; ++stage)
		{
			const cVulkanShaderTranslation *pTrans = apProgram->GetTranslation((eGpuShaderType)stage);
			if(pTrans == NULL) continue;

			////////////////////////////
			// Uniform block
			if(apUniformSizes[stage] > 0)
			{
				vBufferInfos[stage].buffer = apUniforms[stage].mBuffer;
				vBufferInfos[stage].offset = apUniforms[stage].mlOffset;
				vBufferInfos[stage].range = apUniformSizes[stage];

				VkWriteDescriptorSet write = {};
				write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				write.dstBinding = stage == eGpuShaderType_Vertex ? kVulkanBinding_VertexUniforms : kVulkanBinding_FragmentUniforms;
				write.descriptorCount = 1;
				write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
				write.pBufferInfo = &vBufferInfos[stage];
				vWrites[lWriteNum++] = write;
			}

			////////////////////////////
			// Samplers, each takes the texture from its unit
			const std::vector<int>& vUnits = apProgram->GetSamplerUnits((eGpuShaderType)stage);
			for(size_t i=0; i<pTrans->mvSamplers.size(); ++i)
			{
				if(lImageNum >= kVulkanMaxFragmentSamplers + kVulkanMaxVertexSamplers) break;
				const cVulkanSamplerVar& var = pTrans->mvSamplers[i];

				int lUnit = i < vUnits.size() ? vUnits[i] : 0;
				cVulkanTexture *pTex = NULL;
				if(lUnit >= 0 && lUnit < kMaxTextureUnits) pTex = static_cast<cVulkanTexture*>(mvCurrentTexture[lUnit]);

				cVulkanImage *pImage = pTex ? pTex->GetCurrentImage() : NULL;
				if(pImage == NULL || SamplerTypeFits(var.mType, pTex->GetSamplerType())==false ||
					(IsShadowSampler(var.mType) && pTex->IsDepth()==false))
				{
					pTex = mvDummyTexture[var.mType];
					pImage = pTex->GetCurrentImage();
				}

				cVulkanSamplerKey key;
				pTex->GetSamplerKey(&key);
				if(IsShadowSampler(var.mType))
				{
					if(key.mlCompare == 0){ key.mlCompare = 1; key.mlCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;}
				}
				else
				{
					key.mlCompare = 0;
					key.mlCompareOp = 0;
				}

				VkDescriptorImageInfo& imageInfo = vImageInfos[lImageNum++];
				imageInfo.sampler = GetSampler(key);
				imageInfo.imageView = pImage->mView;
				imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

				VkWriteDescriptorSet write = {};
				write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				write.dstBinding = var.mlTempBinding;
				write.descriptorCount = 1;
				write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
				write.pImageInfo = &imageInfo;
				vWrites[lWriteNum++] = write;
			}
		}

		if(lWriteNum > 0)
			mDevice.GetCmdPushDescriptorSet()(aCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mPipelineLayout, 0, lWriteNum, vWrites);
	}

	//-----------------------------------------------------------------------

	VkSampler cLowLevelGraphicsVulkan::GetSampler(const cVulkanSamplerKey& aKey)
	{
		tVulkanSamplerMapIt it = m_mapSamplers.find(aKey);
		if(it != m_mapSamplers.end()) return it->second;

		VkSamplerCreateInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		info.magFilter = (VkFilter)aKey.mlMagFilter;
		info.minFilter = (VkFilter)aKey.mlMinFilter;
		info.mipmapMode = (VkSamplerMipmapMode)aKey.mlMipMode;
		info.addressModeU = (VkSamplerAddressMode)aKey.mlWrap[0];
		info.addressModeV = (VkSamplerAddressMode)aKey.mlWrap[1];
		info.addressModeW = (VkSamplerAddressMode)aKey.mlWrap[2];
		info.anisotropyEnable = aKey.mfAnisotropy > 1.0f ? VK_TRUE : VK_FALSE;
		info.maxAnisotropy = aKey.mfAnisotropy > 1.0f ? aKey.mfAnisotropy : 1.0f;
		info.compareEnable = aKey.mlCompare ? VK_TRUE : VK_FALSE;
		info.compareOp = (VkCompareOp)aKey.mlCompareOp;
		info.minLod = 0;
		info.maxLod = aKey.mlHasMips ? VK_LOD_CLAMP_NONE : 0.0f;
		info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
		info.unnormalizedCoordinates = aKey.mlUnnormalized ? VK_TRUE : VK_FALSE;
		if(aKey.mlUnnormalized)
		{
			info.minFilter = info.magFilter;
			info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			info.anisotropyEnable = VK_FALSE;
			info.compareEnable = VK_FALSE;
			info.maxLod = 0;
		}

		VkSampler sampler = VK_NULL_HANDLE;
		if(vkCreateSampler(mDevice.GetDevice(), &info, NULL, &sampler) != VK_SUCCESS)
		{
			Error("Could not create Vulkan sampler\n");
		}
		m_mapSamplers[aKey] = sampler;
		return sampler;
	}

	//-----------------------------------------------------------------------

	VkFormat cLowLevelGraphicsVulkan::GetDepthFormat(int alBits)
	{
		return alBits <= 16 ? VK_FORMAT_D16_UNORM : VK_FORMAT_D32_SFLOAT;
	}

	//-----------------------------------------------------------------------

	cVulkanRingAlloc cLowLevelGraphicsVulkan::GetDefaultAttributes()
	{
		//The current values in OpenGL: position (0,0,0,1), normal (0,0,1), current color, tex coords
		cVulkanRingAlloc alloc = AllocRing(kVulkanAttrib_Count*16, 16);
		float *pData = (float*)alloc.mpData;
		float vDefaults[kVulkanAttrib_Count][4] = {
			{0,0,0,1}, {0,0,1,0}, {mCurrentColor.r, mCurrentColor.g, mCurrentColor.b, mCurrentColor.a}, {0,0,0,1},
			{0,0,0,1}, {0,0,0,1}, {0,0,0,1}, {0,0,0,1}, {0,0,0,1} };
		for(int i=0; i<5; ++i)
		{
			vDefaults[kVulkanAttrib_Texture0+i][0] = mvImmediateTexCoord[i].x;
			vDefaults[kVulkanAttrib_Texture0+i][1] = mvImmediateTexCoord[i].y;
			vDefaults[kVulkanAttrib_Texture0+i][2] = mvImmediateTexCoord[i].z;
		}
		memcpy(pData, vDefaults, sizeof(vDefaults));
		return alloc;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::Draw(	const cVulkanVertexInput& aInput, eVertexBufferDrawType aDrawType,
										VkBuffer aIndexBuffer, VkDeviceSize alIndexOffset, unsigned int alCount)
	{
		if(alCount == 0) return;
		VkCommandBuffer cmd = GetCommandBuffer();

		cVulkanProgram *pProgram = mpCurrentProgram ? mpCurrentProgram : GetFixedFunctionProgram();
		if(pProgram == NULL || pProgram->IsLinked()==false || pProgram->GetModule(eGpuShaderType_Vertex)==VK_NULL_HANDLE) return;

		BeginRenderingIfNeeded();

		////////////////////////////////
		// Vertex input, missing attributes get the current values
		unsigned int lMask = pProgram->GetAttributeMask();
		cVulkanVertexInput input;
		cVulkanRingAlloc defaults;
		bool bHasDefaults = false;
		cVulkanPipelineKey key;
		for(int i=0; i<kVulkanAttrib_Count; ++i)
		{
			if((lMask & (1<<i))==0) continue;
			if(aInput.mvBuffer[i] != VK_NULL_HANDLE && aInput.mvFormat[i] != VK_FORMAT_UNDEFINED)
			{
				input.Set(i, aInput.mvBuffer[i], aInput.mvOffset[i], aInput.mvStride[i], aInput.mvFormat[i]);
			}
			else
			{
				if(bHasDefaults==false){ defaults = GetDefaultAttributes(); bHasDefaults = true;}
				input.Set(i, defaults.mBuffer, defaults.mlOffset + i*16, 0, VK_FORMAT_R32G32B32A32_SFLOAT);
			}
			key.mlVertexStride[i] = input.mvStride[i];
			key.mlVertexFormat[i] = input.mvFormat[i];
		}

		////////////////////////////////
		// Pipeline
		key.mlProgramId = pProgram->GetId();
		key.mlTopology = GetVulkanTopology(aDrawType);
		key.mlBlendActive = mbBlendActive ? 1 : 0;
		if(mbBlendActive)
		{
			for(int i=0; i<4; ++i) key.mlBlendFunc[i] = GetVulkanBlendFactor(mvBlendFunc[i]);
		}
		key.mlColorWriteMask =	(mvColorWrite[0] ? VK_COLOR_COMPONENT_R_BIT : 0) | (mvColorWrite[1] ? VK_COLOR_COMPONENT_G_BIT : 0) |
								(mvColorWrite[2] ? VK_COLOR_COMPONENT_B_BIT : 0) | (mvColorWrite[3] ? VK_COLOR_COMPONENT_A_BIT : 0);
		key.mlColorFormatNum = mRenderTarget.mlColorNum;
		for(int i=0; i<mRenderTarget.mlColorNum; ++i) key.mlColorFormat[i] = mRenderTarget.mvColorFormat[i];
		key.mlDepthFormat = mRenderTarget.mDepthFormat;
		key.mlStencilFormat = mRenderTarget.mStencilFormat;

		VkPipeline pipeline = GetPipeline(key, pProgram);
		if(pipeline == VK_NULL_HANDLE) return;

		////////////////////////////////
		// Uniforms, the program's values with the built-ins of now
		cVulkanRingAlloc vUniforms[2];
		int vUniformSizes[2] = { 0, 0 };
		for(int stage=0; stage<2; ++stage)
		{
			std::vector<unsigned char>& vData = pProgram->GetUniformData((eGpuShaderType)stage);
			if(vData.empty()) continue;
			vUniformSizes[stage] = (int)vData.size();
			vUniforms[stage] = AllocRing(vData.size(), mlUniformAlign);
			memcpy(vUniforms[stage].mpData, &vData[0], vData.size());
			WriteBuiltins(pProgram, (eGpuShaderType)stage, (unsigned char*)vUniforms[stage].mpData);
		}

		if(pipeline != mBoundPipeline)
		{
			vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
			mBoundPipeline = pipeline;
		}
		SetDynamicState(cmd);
		PushDescriptors(cmd, pProgram, vUniforms, vUniformSizes);

		for(int i=0; i<kVulkanAttrib_Count; ++i)
		{
			if(input.mvFormat[i] == VK_FORMAT_UNDEFINED) continue;
			vkCmdBindVertexBuffers(cmd, i, 1, &input.mvBuffer[i], &input.mvOffset[i]);
		}

		if(aIndexBuffer)
		{
			vkCmdBindIndexBuffer(cmd, aIndexBuffer, alIndexOffset, VK_INDEX_TYPE_UINT32);
			vkCmdDrawIndexed(cmd, alCount, 1, 0, 0, 0);
		}
		else
		{
			vkCmdDraw(cmd, alCount, 1, 0, 0);
		}
		mbWorkRecorded = true;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// IMMEDIATE MODE
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::ImmediateBegin()
	{
		mvImmediateVertices.clear();
	}

	void cLowLevelGraphicsVulkan::ImmediateVertex(const cVector3f& avPos)
	{
		mvImmediateVertices.push_back(avPos.x);
		mvImmediateVertices.push_back(avPos.y);
		mvImmediateVertices.push_back(avPos.z);
		mvImmediateVertices.push_back(mCurrentColor.r);
		mvImmediateVertices.push_back(mCurrentColor.g);
		mvImmediateVertices.push_back(mCurrentColor.b);
		mvImmediateVertices.push_back(mCurrentColor.a);
		for(int i=0; i<5; ++i)
		{
			mvImmediateVertices.push_back(mvImmediateTexCoord[i].x);
			mvImmediateVertices.push_back(mvImmediateTexCoord[i].y);
			mvImmediateVertices.push_back(mvImmediateTexCoord[i].z);
		}
	}

	void cLowLevelGraphicsVulkan::ImmediateEnd(eVertexBufferDrawType aDrawType)
	{
		int lVertexNum = (int)mvImmediateVertices.size() / kImmediateStride;
		if(lVertexNum == 0) return;

		const float *pVertices = &mvImmediateVertices[0];
		size_t lVertexBytes = kImmediateStride * sizeof(float);
		cVulkanRingAlloc ring;

		//Quads to triangles
		if(aDrawType == eVertexBufferDrawType_Quad)
		{
			static const int vOrder[6] = { 0, 1, 2, 0, 2, 3 };
			int lQuadNum = lVertexNum / 4;
			if(lQuadNum == 0) return;

			ring = AllocRing(lQuadNum * 6 * lVertexBytes, 16);
			float *pDest = (float*)ring.mpData;
			for(int quad=0; quad<lQuadNum; ++quad)
			for(int i=0; i<6; ++i)
			{
				memcpy(pDest, pVertices + (quad*4 + vOrder[i])*kImmediateStride, lVertexBytes);
				pDest += kImmediateStride;
			}
			lVertexNum = lQuadNum * 6;
			aDrawType = eVertexBufferDrawType_Tri;
		}
		else
		{
			ring = AllocRing(lVertexNum * lVertexBytes, 16);
			memcpy(ring.mpData, pVertices, lVertexNum * lVertexBytes);
		}

		unsigned int lStride = kImmediateStride * sizeof(float);
		cVulkanVertexInput input;
		input.Set(kVulkanAttrib_Position, ring.mBuffer, ring.mlOffset, lStride, VK_FORMAT_R32G32B32_SFLOAT);
		input.Set(kVulkanAttrib_Color0, ring.mBuffer, ring.mlOffset + 12, lStride, VK_FORMAT_R32G32B32A32_SFLOAT);
		for(int i=0; i<5; ++i)
			input.Set(kVulkanAttrib_Texture0 + i, ring.mBuffer, ring.mlOffset + 28 + i*12, lStride, VK_FORMAT_R32G32B32_SFLOAT);

		Draw(input, aDrawType, VK_NULL_HANDLE, 0, (unsigned int)lVertexNum);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::DrawTriangle(tVertexVec& avVtx)
	{
		assert(avVtx.size()==3);

		ImmediateBegin();
		for(int i=0; i<3; ++i)
		{
			mvImmediateTexCoord[0] = avVtx[i].tex;
			mCurrentColor = avVtx[i].col;
			ImmediateVertex(avVtx[i].pos);
		}
		ImmediateEnd(eVertexBufferDrawType_Tri);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::DrawQuad(const cVector3f &avPos,const cVector2f &avSize,const cColor& aColor)
	{
		DrawQuad(avPos, avSize, cVector2f(0,0), cVector2f(1,1), aColor);
	}

	void cLowLevelGraphicsVulkan::DrawQuad(	const cVector3f &avPos,const cVector2f &avSize,
											const cVector2f &avMinTexCoord,const cVector2f &avMaxTexCoord,
											const cColor& aColor)
	{
		mCurrentColor = aColor;
		ImmediateBegin();
		mvImmediateTexCoord[0] = cVector3f(avMinTexCoord.x, avMinTexCoord.y, 0); ImmediateVertex(cVector3f(avPos.x, avPos.y, avPos.z));
		mvImmediateTexCoord[0] = cVector3f(avMaxTexCoord.x, avMinTexCoord.y, 0); ImmediateVertex(cVector3f(avPos.x+avSize.x, avPos.y, avPos.z));
		mvImmediateTexCoord[0] = cVector3f(avMaxTexCoord.x, avMaxTexCoord.y, 0); ImmediateVertex(cVector3f(avPos.x+avSize.x, avPos.y+avSize.y, avPos.z));
		mvImmediateTexCoord[0] = cVector3f(avMinTexCoord.x, avMaxTexCoord.y, 0); ImmediateVertex(cVector3f(avPos.x, avPos.y+avSize.y, avPos.z));
		ImmediateEnd(eVertexBufferDrawType_Quad);
	}

	void cLowLevelGraphicsVulkan::DrawQuad(	const cVector3f &avPos,const cVector2f &avSize,
											const cVector2f &avMinTexCoord0,const cVector2f &avMaxTexCoord0,
											const cVector2f &avMinTexCoord1,const cVector2f &avMaxTexCoord1,
											const cColor& aColor)
	{
		mCurrentColor = aColor;
		ImmediateBegin();
		mvImmediateTexCoord[0] = cVector3f(avMinTexCoord0.x, avMinTexCoord0.y, 0);
		mvImmediateTexCoord[1] = cVector3f(avMinTexCoord1.x, avMinTexCoord1.y, 0);
		ImmediateVertex(cVector3f(avPos.x, avPos.y, avPos.z));
		mvImmediateTexCoord[0] = cVector3f(avMaxTexCoord0.x, avMinTexCoord0.y, 0);
		mvImmediateTexCoord[1] = cVector3f(avMaxTexCoord1.x, avMinTexCoord1.y, 0);
		ImmediateVertex(cVector3f(avPos.x+avSize.x, avPos.y, avPos.z));
		mvImmediateTexCoord[0] = cVector3f(avMaxTexCoord0.x, avMaxTexCoord0.y, 0);
		mvImmediateTexCoord[1] = cVector3f(avMaxTexCoord1.x, avMaxTexCoord1.y, 0);
		ImmediateVertex(cVector3f(avPos.x+avSize.x, avPos.y+avSize.y, avPos.z));
		mvImmediateTexCoord[0] = cVector3f(avMinTexCoord0.x, avMaxTexCoord0.y, 0);
		mvImmediateTexCoord[1] = cVector3f(avMinTexCoord1.x, avMaxTexCoord1.y, 0);
		ImmediateVertex(cVector3f(avPos.x, avPos.y+avSize.y, avPos.z));
		ImmediateEnd(eVertexBufferDrawType_Quad);
	}

	void cLowLevelGraphicsVulkan::DrawQuad(const tVertexVec &avVtx)
	{
		assert(avVtx.size()==4);

		ImmediateBegin();
		for(int i=0; i<4; ++i)
		{
			mvImmediateTexCoord[0] = avVtx[i].tex;
			mCurrentColor = avVtx[i].col;
			ImmediateVertex(avVtx[i].pos);
		}
		ImmediateEnd(eVertexBufferDrawType_Quad);
	}

	void cLowLevelGraphicsVulkan::DrawQuadMultiTex(const tVertexVec &avVtx,const tVector3fVec &avExtraUvs)
	{
		int lExtraUnits = (int)avExtraUvs.size()/4;
		if(lExtraUnits > 4) lExtraUnits = 4;
		ImmediateBegin();
		for(int i=0; i<4; ++i)
		{
			mvImmediateTexCoord[0] = avVtx[i].tex;
			for(int unit=0; unit<lExtraUnits; ++unit) mvImmediateTexCoord[unit+1] = avExtraUvs[unit*4 + i];
			mCurrentColor = avVtx[i].col;
			ImmediateVertex(avVtx[i].pos);
		}
		ImmediateEnd(eVertexBufferDrawType_Quad);
	}

	void cLowLevelGraphicsVulkan::DrawQuad(const tVertexVec &avVtx, const cColor aCol)
	{
		assert(avVtx.size()==4);

		mCurrentColor = aCol;
		ImmediateBegin();
		for(int i=0; i<4; ++i)
		{
			mvImmediateTexCoord[0] = avVtx[i].tex;
			ImmediateVertex(avVtx[i].pos);
		}
		ImmediateEnd(eVertexBufferDrawType_Quad);
	}

	void cLowLevelGraphicsVulkan::DrawQuad(const tVertexVec &avVtx,const float afZ)
	{
		assert(avVtx.size()==4);

		ImmediateBegin();
		for(int i=0; i<4; ++i)
		{
			mvImmediateTexCoord[0] = cVector3f(avVtx[i].tex.x, avVtx[i].tex.y, afZ);
			mCurrentColor = avVtx[i].col;
			ImmediateVertex(avVtx[i].pos);
		}
		ImmediateEnd(eVertexBufferDrawType_Quad);
	}

	void cLowLevelGraphicsVulkan::DrawQuad(const tVertexVec &avVtx,const float afZ,const cColor &aCol)
	{
		assert(avVtx.size()==4);

		mCurrentColor = aCol;
		ImmediateBegin();
		for(int i=0; i<4; ++i)
		{
			mvImmediateTexCoord[0] = cVector3f(avVtx[i].tex.x, avVtx[i].tex.y, afZ);
			ImmediateVertex(avVtx[i].pos);
		}
		ImmediateEnd(eVertexBufferDrawType_Quad);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::DrawLine(const cVector3f& avBegin, const cVector3f& avEnd, cColor aCol)
	{
		mCurrentColor = aCol;
		ImmediateBegin();
		ImmediateVertex(avBegin);
		ImmediateVertex(avEnd);
		ImmediateEnd(eVertexBufferDrawType_Line);
	}

	void cLowLevelGraphicsVulkan::DrawLine(const cVector3f& avBegin, const cColor& aBeginCol, const cVector3f& avEnd, const cColor& aEndCol)
	{
		ImmediateBegin();
		mCurrentColor = aBeginCol;
		ImmediateVertex(avBegin);
		mCurrentColor = aEndCol;
		ImmediateVertex(avEnd);
		ImmediateEnd(eVertexBufferDrawType_Line);
	}

	void cLowLevelGraphicsVulkan::DrawBoxMinMax(const cVector3f& avMin, const cVector3f& avMax, cColor aCol)
	{
		mCurrentColor = aCol;
		ImmediateBegin();
		//Pos Z Quad
		ImmediateVertex(cVector3f(avMax.x,avMax.y,avMax.z)); ImmediateVertex(cVector3f(avMin.x,avMax.y,avMax.z));
		ImmediateVertex(cVector3f(avMax.x,avMax.y,avMax.z)); ImmediateVertex(cVector3f(avMax.x,avMin.y,avMax.z));
		ImmediateVertex(cVector3f(avMin.x,avMax.y,avMax.z)); ImmediateVertex(cVector3f(avMin.x,avMin.y,avMax.z));
		ImmediateVertex(cVector3f(avMin.x,avMin.y,avMax.z)); ImmediateVertex(cVector3f(avMax.x,avMin.y,avMax.z));
		//Neg Z Quad
		ImmediateVertex(cVector3f(avMax.x,avMax.y,avMin.z)); ImmediateVertex(cVector3f(avMin.x,avMax.y,avMin.z));
		ImmediateVertex(cVector3f(avMax.x,avMax.y,avMin.z)); ImmediateVertex(cVector3f(avMax.x,avMin.y,avMin.z));
		ImmediateVertex(cVector3f(avMin.x,avMax.y,avMin.z)); ImmediateVertex(cVector3f(avMin.x,avMin.y,avMin.z));
		ImmediateVertex(cVector3f(avMin.x,avMin.y,avMin.z)); ImmediateVertex(cVector3f(avMax.x,avMin.y,avMin.z));
		//Lines between
		ImmediateVertex(cVector3f(avMax.x,avMax.y,avMax.z)); ImmediateVertex(cVector3f(avMax.x,avMax.y,avMin.z));
		ImmediateVertex(cVector3f(avMin.x,avMax.y,avMax.z)); ImmediateVertex(cVector3f(avMin.x,avMax.y,avMin.z));
		ImmediateVertex(cVector3f(avMin.x,avMin.y,avMax.z)); ImmediateVertex(cVector3f(avMin.x,avMin.y,avMin.z));
		ImmediateVertex(cVector3f(avMax.x,avMin.y,avMax.z)); ImmediateVertex(cVector3f(avMax.x,avMin.y,avMin.z));
		ImmediateEnd(eVertexBufferDrawType_Line);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::ImmediateCircle(const cVector3f& avPos, float afRadius, int alAxis)
	{
		int lSegments = 32;
		float fAngleStep = k2Pif /(float)lSegments;
		for(float a=0; a< k2Pif; a+= fAngleStep)
		for(int i=0; i<2; ++i)
		{
			float fSin = sin(a + fAngleStep*(float)i)*afRadius;
			float fCos = cos(a + fAngleStep*(float)i)*afRadius;

			if(alAxis==0)		ImmediateVertex(cVector3f(avPos.x, avPos.y + fSin, avPos.z + fCos));
			else if(alAxis==1)	ImmediateVertex(cVector3f(avPos.x + fCos, avPos.y, avPos.z + fSin));
			else				ImmediateVertex(cVector3f(avPos.x + fCos, avPos.y + fSin, avPos.z));
		}
	}

	void cLowLevelGraphicsVulkan::DrawSphere(const cVector3f& avPos, float afRadius, cColor aCol)
	{
		mCurrentColor = aCol;
		ImmediateBegin();
		for(int axis=0; axis<3; ++axis) ImmediateCircle(avPos, afRadius, axis);
		ImmediateEnd(eVertexBufferDrawType_Line);
	}

	void cLowLevelGraphicsVulkan::DrawSphere(const cVector3f& avPos, float afRadius, cColor aColX, cColor aColY, cColor aColZ)
	{
		//Only this version changes state, same as in the OpenGL backend
		SetTexture(0,NULL);
		SetBlendActive(false);

		ImmediateBegin();
		mCurrentColor = aColX;
		ImmediateCircle(avPos, afRadius, 0);
		mCurrentColor = aColY;
		ImmediateCircle(avPos, afRadius, 1);
		mCurrentColor = aColZ;
		ImmediateCircle(avPos, afRadius, 2);
		ImmediateEnd(eVertexBufferDrawType_Line);
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::DrawLineQuad(const cRect2f& aRect, float afZ, cColor aCol)
	{
		mCurrentColor = aCol;
		ImmediateBegin();
		ImmediateVertex(cVector3f(aRect.x,aRect.y,afZ));
		ImmediateVertex(cVector3f(aRect.x+aRect.w,aRect.y,afZ));
		ImmediateVertex(cVector3f(aRect.x+aRect.w,aRect.y+aRect.h,afZ));
		ImmediateVertex(cVector3f(aRect.x,aRect.y+aRect.h,afZ));
		ImmediateVertex(cVector3f(aRect.x,aRect.y,afZ));
		ImmediateEnd(eVertexBufferDrawType_LineStrip);
	}

	void cLowLevelGraphicsVulkan::DrawLineQuad(const cVector3f &avPos,const cVector2f &avSize, cColor aCol)
	{
		mCurrentColor = aCol;
		ImmediateBegin();
		ImmediateVertex(cVector3f(avPos.x,avPos.y,avPos.z));
		ImmediateVertex(cVector3f(avPos.x+avSize.x,avPos.y,avPos.z));
		ImmediateVertex(cVector3f(avPos.x+avSize.x,avPos.y+avSize.y,avPos.z));
		ImmediateVertex(cVector3f(avPos.x,avPos.y+avSize.y,avPos.z));
		ImmediateVertex(cVector3f(avPos.x,avPos.y,avPos.z));
		ImmediateEnd(eVertexBufferDrawType_LineStrip);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// VERTEX BATCHING
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::AddBatchVertex(const cVector3f& avPos, const cColor& aColor, const cVector3f& avTex, const cVector3f *apNormal)
	{
		if(mlVertexCount + mlBatchStride > mlBatchStride * mlBatchArraySize) return;

		float *pV = &mpVertexArray[mlVertexCount];
		pV[0] = avPos.x;	pV[1] = avPos.y;	pV[2] = avPos.z;
		pV[3] = aColor.r;	pV[4] = aColor.g;	pV[5] = aColor.b;	pV[6] = aColor.a;
		pV[7] = avTex.x;	pV[8] = avTex.y;	pV[9] = avTex.z;
		if(apNormal)
		{
			pV[10] = apNormal->x;	pV[11] = apNormal->y;	pV[12] = apNormal->z;
		}
		mlVertexCount += mlBatchStride;
	}

	void cLowLevelGraphicsVulkan::AddVertexToBatch(const cVertex *apVtx)
	{
		AddBatchVertex(apVtx->pos, apVtx->col, apVtx->tex, &apVtx->norm);
	}

	void cLowLevelGraphicsVulkan::AddVertexToBatch(const cVertex *apVtx, const cVector3f* avTransform)
	{
		AddBatchVertex(apVtx->pos + *avTransform, apVtx->col, apVtx->tex, &apVtx->norm);
	}

	void cLowLevelGraphicsVulkan::AddVertexToBatch(const cVertex *apVtx, const cMatrixf* aMtx)
	{
		//Not used, empty in the OpenGL backend too
	}

	void cLowLevelGraphicsVulkan::AddVertexToBatch_Size2D(const cVertex *apVtx, const cVector3f* avTransform,
														const cColor* apCol,const float& mfW, const float& mfH)
	{
		AddBatchVertex(cVector3f(avTransform->x + mfW, avTransform->y + mfH, avTransform->z), *apCol, apVtx->tex, NULL);
	}

	void cLowLevelGraphicsVulkan::AddVertexToBatch_Raw(const cVector3f& avPos, const cColor &aColor, const cVector3f& avTex)
	{
		AddBatchVertex(avPos, aColor, avTex, NULL);
	}

	void cLowLevelGraphicsVulkan::AddIndexToBatch(int alIndex)
	{
		if(mlIndexCount >= mlBatchArraySize) return;
		mpIndexArray[mlIndexCount++] = alIndex;
	}

	void cLowLevelGraphicsVulkan::AddTexCoordToBatch(unsigned int alUnit,const cVector3f *apCoord)
	{
		//The OpenGL backend points units 0-2 at the vertex tex coords when flushing, so extra coords are never drawn
	}

	void cLowLevelGraphicsVulkan::SetBatchTextureUnitActive(unsigned int alUnit,bool abActive)
	{
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::FlushBatch(eVertexBufferDrawType aDrawType, tVtxBatchFlag aTypeFlags, bool abAutoClear)
	{
		if(mlIndexCount > 0 && mlVertexCount > 0)
		{
			int lIndexNum;
			cVulkanRingAlloc indices = AllocIndices(mpIndexArray, mlIndexCount, &aDrawType, &lIndexNum);
			cVulkanRingAlloc vertices = AllocRing(mlVertexCount*sizeof(float), 16);
			memcpy(vertices.mpData, mpVertexArray, mlVertexCount*sizeof(float));

			//All texture units use the same coords, like in the OpenGL backend
			static const tVtxBatchFlag vTexFlags[3] = { eVtxBatchFlag_Texture0, eVtxBatchFlag_Texture1, eVtxBatchFlag_Texture2 };

			unsigned int lStride = mlBatchStride*sizeof(float);
			cVulkanVertexInput input;
			if(aTypeFlags & eVtxBatchFlag_Position)	input.Set(kVulkanAttrib_Position, vertices.mBuffer, vertices.mlOffset, lStride, VK_FORMAT_R32G32B32_SFLOAT);
			if(aTypeFlags & eVtxBatchFlag_Color0)	input.Set(kVulkanAttrib_Color0, vertices.mBuffer, vertices.mlOffset + 12, lStride, VK_FORMAT_R32G32B32A32_SFLOAT);
			if(aTypeFlags & eVtxBatchFlag_Normal)	input.Set(kVulkanAttrib_Normal, vertices.mBuffer, vertices.mlOffset + 40, lStride, VK_FORMAT_R32G32B32_SFLOAT);
			for(int i=0; i<3; ++i)
			{
				if(aTypeFlags & vTexFlags[i]) input.Set(kVulkanAttrib_Texture0+i, vertices.mBuffer, vertices.mlOffset + 28, lStride, VK_FORMAT_R32G32B32_SFLOAT);
			}

			Draw(input, aDrawType, indices.mBuffer, indices.mlOffset, (unsigned int)lIndexNum);
		}

		if(abAutoClear) ClearBatch();
	}

	void cLowLevelGraphicsVulkan::FlushTriBatch(tVtxBatchFlag aTypeFlags, bool abAutoClear)
	{
		FlushBatch(eVertexBufferDrawType_Tri, aTypeFlags, abAutoClear);
	}

	void cLowLevelGraphicsVulkan::FlushQuadBatch(tVtxBatchFlag aTypeFlags, bool abAutoClear)
	{
		FlushBatch(eVertexBufferDrawType_Quad, aTypeFlags, abAutoClear);
	}

	void cLowLevelGraphicsVulkan::ClearBatch()
	{
		mlIndexCount = 0;
		mlVertexCount = 0;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// OBJECT TRACKING
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::OnTextureDestroyed(cVulkanTexture *apTexture)
	{
		for(int i=0; i<kMaxTextureUnits; ++i)
		{
			if(mvCurrentTexture[i] == apTexture) mvCurrentTexture[i] = NULL;
		}
		for(size_t i=0; i<mvFrameBuffers.size(); ++i) mvFrameBuffers[i]->OnTextureDestroyed(apTexture);
	}

	void cLowLevelGraphicsVulkan::OnFrameBufferDestroyed(cVulkanFrameBuffer *apFrameBuffer)
	{
		if(mpFrameBuffer == apFrameBuffer)
		{
			EndRendering();
			mpFrameBuffer = NULL;
		}
		for(size_t i=0; i<mvFrameBuffers.size(); ++i)
		{
			if(mvFrameBuffers[i] == apFrameBuffer)
			{
				mvFrameBuffers.erase(mvFrameBuffers.begin() + i);
				break;
			}
		}
	}

	void cLowLevelGraphicsVulkan::OnProgramDestroyed(cVulkanProgram *apProgram)
	{
		if(mpCurrentProgram == apProgram) mpCurrentProgram = NULL;

		//Its pipelines can not be used again
		mLastPipeline = VK_NULL_HANDLE;
		tVulkanPipelineMapIt it = m_mapPipelines.begin();
		while(it != m_mapPipelines.end())
		{
			if(it->first.mlProgramId == apProgram->GetId())
			{
				if(it->second) mDevice.DeferDelete(eVulkanDeferredType_Pipeline, (unsigned long long)it->second);
				m_mapPipelines.erase(it++);
			}
			else
			{
				++it;
			}
		}
	}

	void cLowLevelGraphicsVulkan::OnDepthStencilBufferDestroyed(cVulkanDepthStencilBuffer *apBuffer)
	{
		for(size_t i=0; i<mvFrameBuffers.size(); ++i) mvFrameBuffers[i]->OnDepthStencilBufferDestroyed(apBuffer);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// OCCLUSION QUERIES
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cLowLevelGraphicsVulkan::BeginQuery(int *apSlot, unsigned int *apFrameCount)
	{
		BeginRenderingIfNeeded();

		if(mlActiveQuery >= 0)
		{
			vkCmdEndQuery(mCurrentCmd, mvQueryPool[mDevice.GetCurrentFrameIndex()], mlActiveQuery);
			mlActiveQuery = -1;
		}

		if(mlQueryUsed >= mlQueryCount)
		{
			if(mbQueryPoolFullWarned==false)
			{
				Warning("Vulkan: more than %d occlusion queries in a frame, the rest count as visible\n", mlQueryCount);
				mbQueryPoolFullWarned = true;
			}
			return false;
		}

		int lIdx = mDevice.GetCurrentFrameIndex();
		*apSlot = mlQueryUsed++;
		*apFrameCount = mvQueryPoolFrame[lIdx];

		vkCmdBeginQuery(mCurrentCmd, mvQueryPool[lIdx], *apSlot,
						mDevice.GetOcclusionQueryPreciseSupported() ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
		mlActiveQuery = *apSlot;
		mbWorkRecorded = true;
		return true;
	}

	void cLowLevelGraphicsVulkan::EndQuery(int alSlot)
	{
		if(mlActiveQuery != alSlot || mbRenderingActive==false) return;
		vkCmdEndQuery(mCurrentCmd, mvQueryPool[mDevice.GetCurrentFrameIndex()], alSlot);
		mlActiveQuery = -1;
	}

	bool cLowLevelGraphicsVulkan::GetQueryResult(int alSlot, unsigned int alFrameCount, unsigned int *apSampleCount)
	{
		const bool bReady = ReadQueryResult(alSlot, alFrameCount, apSampleCount);

		//The engine asks again and again until it is ready. With more time in between it did something else.
		const double fMaxPollTime = 0.02;
		if(bReady==false || mlLastPolledQuery == alSlot)
		{
			const double fTime = GetTimeInMs();
			if(mlLastPolledQuery == alSlot && fTime - mfLastQueryPollTime < fMaxPollTime)
			{
				mvFrameCpuTimes[eVulkanFrameWait_Query] += fTime - mfLastQueryPollTime;
			}
			mfLastQueryPollTime = fTime;
			mlLastPolledQuery = bReady ? -1 : alSlot;
		}
		return bReady;
	}

	bool cLowLevelGraphicsVulkan::ReadQueryResult(int alSlot, unsigned int alFrameCount, unsigned int *apSampleCount)
	{
		//If the pool was reused by a later frame or there is an error, count as visible
		*apSampleCount = kVulkanQuerySamplesVisible;

		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			if(mvQueryPoolFrame[i] != alFrameCount) continue;

			unsigned int lResult = 0;
			VkResult result = vkGetQueryPoolResults(mDevice.GetDevice(), mvQueryPool[i], alSlot, 1, sizeof(lResult), &lResult, sizeof(lResult), 0);
			if(result == VK_NOT_READY) return false;
			if(result == VK_SUCCESS) *apSampleCount = lResult;
			break;
		}

		return true;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// FRAME TIMES
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	double cLowLevelGraphicsVulkan::GetTimeInMs()
	{
		return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency();
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::WriteFrameTimer(eVulkanFrameTimer aTimer)
	{
		const int lIdx = mDevice.GetCurrentFrameIndex();
		if(mvFrameTimerPool[lIdx]==VK_NULL_HANDLE || mDevice.IsFrameStarted()==false) return;
		if(mvFrameTimersWritten[lIdx] & (1 << aTimer)) return;

		mvFrameTimersWritten[lIdx] |= 1 << aTimer;
		vkCmdWriteTimestamp2(mCurrentCmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, mvFrameTimerPool[lIdx], aTimer);
	}

	void cLowLevelGraphicsVulkan::WriteFramePartTimer(bool abEnd)
	{
		const int lIdx = mDevice.GetCurrentFrameIndex();
		int& lParts = mvFrameParts[lIdx];
		if(mvFrameTimerPool[lIdx]==VK_NULL_HANDLE || lParts < 0 || lParts >= klMaxFrameParts) return;

		vkCmdWriteTimestamp2(	mCurrentCmd, abEnd ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
								mvFrameTimerPool[lIdx], eVulkanFrameTimer_LastEnum + lParts*2 + (abEnd ? 1 : 0));
		if(abEnd) ++lParts;
	}

	void cLowLevelGraphicsVulkan::ReadFrameTimers()
	{
		const int lIdx = mDevice.GetCurrentFrameIndex();
		if(mvFrameTimerPool[lIdx]==VK_NULL_HANDLE) return;

		//The GPU is done with the frame that used the pool before. Frames without lighting are skipped.
		if(mvFrameTimersWritten[lIdx] == (1 << eVulkanFrameTimer_LastEnum) - 1)
		{
			unsigned long long vTimes[eVulkanFrameTimer_LastEnum];
			VkResult result = vkGetQueryPoolResults(mDevice.GetDevice(), mvFrameTimerPool[lIdx], 0, eVulkanFrameTimer_LastEnum,
													sizeof(vTimes), vTimes, sizeof(vTimes[0]), VK_QUERY_RESULT_64_BIT);
			if(result == VK_SUCCESS)
			{
				const double fToMs = mDevice.GetProperties().limits.timestampPeriod / 1000000.0;
				for(int i=1; i<eVulkanFrameTimer_LastEnum; ++i) mvTotalGpuTimes[i] += (double)(vTimes[i] - vTimes[i-1]) * fToMs;
				++mlGpuTimedFrames;

				////////////////////////////
				// Time between the parts of the frame, the GPU has nothing to do then
				unsigned long long vPartTimes[klMaxFrameParts*2];
				const int lParts = mvFrameParts[lIdx];
				if(lParts > 1 && vkGetQueryPoolResults(	mDevice.GetDevice(), mvFrameTimerPool[lIdx], eVulkanFrameTimer_LastEnum, lParts*2,
														lParts*2*sizeof(vPartTimes[0]), vPartTimes, sizeof(vPartTimes[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
				{
					for(int i=1; i<lParts; ++i)
					{
						if(vPartTimes[i*2] > vPartTimes[i*2-1]) mfTotalGpuIdleTime += (double)(vPartTimes[i*2] - vPartTimes[i*2-1]) * fToMs;
					}
				}
			}
		}

		vkResetQueryPool(mDevice.GetDevice(), mvFrameTimerPool[lIdx], 0, eVulkanFrameTimer_LastEnum + klMaxFrameParts*2);
		mvFrameTimersWritten[lIdx] = 0;
		mvFrameParts[lIdx] = 0;
	}

	//-----------------------------------------------------------------------

	void cLowLevelGraphicsVulkan::AddFrameTimes()
	{
		const double fMaxFrameTime = 250.0;		//Longer than this is loading or the window was not in focus
		const double fSlowFrameTime = 17.5;

		const double fTime = GetTimeInMs();
		const double fFrameTime = fTime - mfFrameEndTime;
		if(mfFrameEndTime > 0 && fFrameTime < fMaxFrameTime)
		{
			mfTotalFrameTime += fFrameTime;
			for(int i=0; i<eVulkanFrameWait_LastEnum; ++i) mvTotalCpuTimes[i] += mvFrameCpuTimes[i];
			++mlTimedFrames;
			if(fFrameTime > fSlowFrameTime) ++mlSlowFrames;
		}

		for(int i=0; i<eVulkanFrameWait_LastEnum; ++i) mvFrameCpuTimes[i] = 0;
		mfFrameEndTime = fTime;
	}

	void cLowLevelGraphicsVulkan::LogFrameTimes()
	{
		if(mlTimedFrames > 0)
		{
			const double fMul = 1.0 / (double)mlTimedFrames;
			double fRest = mfTotalFrameTime;
			for(int i=0; i<eVulkanFrameWait_LastEnum; ++i) fRest -= mvTotalCpuTimes[i];

			Log(" Frame time, average of %d frames: %.2f ms (%.1f fps), %.1f%% took more than 17.5 ms\n", mlTimedFrames, mfTotalFrameTime * fMul,
				1000.0 / (mfTotalFrameTime * fMul), 100.0 * (double)mlSlowFrames * fMul);
			Log("  CPU: drawing %.2f ms, game logic and waiting for the next update %.2f ms, waiting for occlusion queries %.2f ms, for the GPU %.2f ms, for the screen %.2f ms\n",
				fRest * fMul, mvTotalCpuTimes[eVulkanFrameWait_NextFrame] * fMul,
				mvTotalCpuTimes[eVulkanFrameWait_Query] * fMul, mvTotalCpuTimes[eVulkanFrameWait_Fence] * fMul, mvTotalCpuTimes[eVulkanFrameWait_Present] * fMul);
		}
		if(mlGpuTimedFrames > 0)
		{
			const double fMul = 1.0 / (double)mlGpuTimedFrames;
			Log("  GPU: visibility and depth %.2f ms, materials %.2f ms, lighting %.2f ms, after lighting %.2f ms, anti aliasing %.2f ms, waiting for the CPU %.2f ms of that\n",
				mvTotalGpuTimes[eVulkanFrameTimer_GBufferStart] * fMul, mvTotalGpuTimes[eVulkanFrameTimer_LightingStart] * fMul,
				mvTotalGpuTimes[eVulkanFrameTimer_LightingEnd] * fMul, (mvTotalGpuTimes[eVulkanFrameTimer_AntiAliasingStart] + mvTotalGpuTimes[eVulkanFrameTimer_End]) * fMul,
				mvTotalGpuTimes[eVulkanFrameTimer_AntiAliasingEnd] * fMul, mfTotalGpuIdleTime * fMul);
		}

		for(int i=0; i<eVulkanFrameWait_LastEnum; ++i) mvTotalCpuTimes[i] = 0;
		for(int i=0; i<eVulkanFrameTimer_LastEnum; ++i) mvTotalGpuTimes[i] = 0;
		mfTotalFrameTime = 0;
		mfTotalGpuIdleTime = 0;
		mlTimedFrames = 0;
		mlSlowFrames = 0;
		mlGpuTimedFrames = 0;
	}

	//-----------------------------------------------------------------------

}
