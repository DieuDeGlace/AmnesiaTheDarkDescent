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

#include "impl/vulkan/VulkanDevice.h"

#include "system/LowLevelSystem.h"

#include <vma/vk_mem_alloc.h>
#include <cstring>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanDevice::cVulkanDevice()
	{
		mInstance = VK_NULL_HANDLE;
		mDebugMessenger = VK_NULL_HANDLE;
		mPhysicalDevice = VK_NULL_HANDLE;
		mDevice = VK_NULL_HANDLE;
		mQueue = VK_NULL_HANDLE;
		mlQueueFamily = 0;
		mAllocator = NULL;
		mUploadCommandPool = VK_NULL_HANDLE;

		ClearFrames();
		mlFrameIndex = 0;
		mlFrameCount = 0;
		mbFrameStarted = false;
		mlSubmitCount = 0;

		mbValidation = false;
		mlValidationErrors = 0;
		mbAnisotropy = false;
		mbOcclusionQueryPrecise = false;
		mbRayQuery = false;
		mbBufferDeviceAddress = false;
		mpCmdPushDescriptorSet = NULL;
	}

	//-----------------------------------------------------------------------

	cVulkanDevice::~cVulkanDevice()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanDevice::CreateInstance(const std::vector<const char*>& avExtensions, bool abValidation)
	{
		mbValidation = abValidation;

		std::vector<const char*> vExtensions = avExtensions;
		std::vector<const char*> vLayers;

		////////////////////////////
		// Validation layer, only if installed
		if(mbValidation)
		{
			unsigned int lLayerCount=0;
			vkEnumerateInstanceLayerProperties(&lLayerCount, NULL);
			std::vector<VkLayerProperties> vAvailable(lLayerCount);
			vkEnumerateInstanceLayerProperties(&lLayerCount, vAvailable.data());

			bool bFound = false;
			for(size_t i=0; i<vAvailable.size(); ++i)
			{
				if(strcmp(vAvailable[i].layerName, "VK_LAYER_KHRONOS_validation")==0) bFound = true;
			}

			if(bFound)
			{
				vLayers.push_back("VK_LAYER_KHRONOS_validation");
				vExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
			}
			else
			{
				Warning("Vulkan validation layer not found, running without it.\n");
				mbValidation = false;
			}
		}

		////////////////////////////
		// Create instance
		VkApplicationInfo appInfo = {};
		appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		appInfo.pApplicationName = "Amnesia: The Dark Descent";
		appInfo.pEngineName = "HPL2";
		appInfo.apiVersion = VK_API_VERSION_1_3;

		VkInstanceCreateInfo createInfo = {};
		createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		createInfo.pApplicationInfo = &appInfo;
		createInfo.enabledExtensionCount = (unsigned int)vExtensions.size();
		createInfo.ppEnabledExtensionNames = vExtensions.data();
		createInfo.enabledLayerCount = (unsigned int)vLayers.size();
		createInfo.ppEnabledLayerNames = vLayers.data();

		VkResult result = vkCreateInstance(&createInfo, NULL, &mInstance);
		if(result != VK_SUCCESS)
		{
			Error("Could not create Vulkan instance (error %d)\n", result);
			return false;
		}

		////////////////////////////
		// Debug messenger
		if(mbValidation)
		{
			VkDebugUtilsMessengerCreateInfoEXT debugInfo = {};
			debugInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
			debugInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
			debugInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
									VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
			debugInfo.pfnUserCallback = DebugCallback;
			debugInfo.pUserData = this;

			PFN_vkCreateDebugUtilsMessengerEXT pCreateMessenger =
				(PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(mInstance, "vkCreateDebugUtilsMessengerEXT");
			if(pCreateMessenger) pCreateMessenger(mInstance, &debugInfo, NULL, &mDebugMessenger);
		}

		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanDevice::Init(const cVulkanDeviceSettings& aSettings)
	{
		if(mInstance == VK_NULL_HANDLE)
		{
			std::vector<const char*> vNoExtensions;
			if(CreateInstance(vNoExtensions, aSettings.mbValidation)==false) return false;
		}

		if(PickPhysicalDevice(aSettings.mSurface)==false) return false;
		if(CreateDevice(aSettings.mSurface != VK_NULL_HANDLE)==false) return false;

		////////////////////////////
		// Memory allocator
		VmaAllocatorCreateInfo allocatorInfo = {};
		allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
		allocatorInfo.instance = mInstance;
		allocatorInfo.physicalDevice = mPhysicalDevice;
		allocatorInfo.device = mDevice;
		if(mbBufferDeviceAddress) allocatorInfo.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
		if(vmaCreateAllocator(&allocatorInfo, &mAllocator) != VK_SUCCESS)
		{
			Error("Could not create Vulkan memory allocator\n");
			return false;
		}

		if(CreateFrames()==false) return false;

		Log(" Vulkan device: %s (API %d.%d.%d)\n", mProperties.deviceName,
			VK_API_VERSION_MAJOR(mProperties.apiVersion), VK_API_VERSION_MINOR(mProperties.apiVersion),
			VK_API_VERSION_PATCH(mProperties.apiVersion));
		Log("  Vulkan ray query: %s, buffer device address: %s\n",
			mbRayQuery ? "enabled" : "not available",
			mbBufferDeviceAddress ? "enabled" : "not available");

		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::Destroy()
	{
		if(mDevice)
		{
			vkDeviceWaitIdle(mDevice);

			for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
			{
				cVulkanFrame& frame = mvFrames[i];
				RunDeletes(frame);
				if(frame.mFence) vkDestroyFence(mDevice, frame.mFence, NULL);
				if(frame.mImageAvailable) vkDestroySemaphore(mDevice, frame.mImageAvailable, NULL);
				if(frame.mRenderFinished) vkDestroySemaphore(mDevice, frame.mRenderFinished, NULL);
				if(frame.mCommandPool) vkDestroyCommandPool(mDevice, frame.mCommandPool, NULL);
			}
			ClearFrames();

			if(mUploadCommandPool) vkDestroyCommandPool(mDevice, mUploadCommandPool, NULL);
			mUploadCommandPool = VK_NULL_HANDLE;

			if(mAllocator) vmaDestroyAllocator(mAllocator);
			mAllocator = NULL;

			vkDestroyDevice(mDevice, NULL);
			mDevice = VK_NULL_HANDLE;
		}

		if(mInstance)
		{
			if(mDebugMessenger)
			{
				PFN_vkDestroyDebugUtilsMessengerEXT pDestroyMessenger =
					(PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(mInstance, "vkDestroyDebugUtilsMessengerEXT");
				if(pDestroyMessenger) pDestroyMessenger(mInstance, mDebugMessenger, NULL);
				mDebugMessenger = VK_NULL_HANDLE;
			}

			vkDestroyInstance(mInstance, NULL);
			mInstance = VK_NULL_HANDLE;
		}
	}

	//-----------------------------------------------------------------------

	VkCommandBuffer cVulkanDevice::BeginFrame()
	{
		cVulkanFrame& frame = mvFrames[mlFrameIndex];

		//Wait until the GPU is done with the last use of this frame
		vkWaitForFences(mDevice, 1, &frame.mFence, VK_TRUE, UINT64_MAX);
		vkResetFences(mDevice, 1, &frame.mFence);

		//Everything this frame used is done (and earlier frames, the queue finishes in order)
		RunDeletes(frame);

		vkResetCommandPool(mDevice, frame.mCommandPool, 0);
		frame.mlCommandBufferNum = 0;

		mbFrameStarted = true;
		return BeginNextCommandBuffer(frame);
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::EndFrame(VkSemaphore aWaitSemaphore, VkPipelineStageFlags2 aWaitStage, VkSemaphore aSignalSemaphore)
	{
		if(mbFrameStarted==false) return;

		cVulkanFrame& frame = mvFrames[mlFrameIndex];
		SubmitCommandBuffer(frame, frame.mFence, aWaitSemaphore, aWaitStage, aSignalSemaphore);

		mbFrameStarted = false;
		mlFrameIndex = (mlFrameIndex + 1) % kVulkanMaxFramesInFlight;
		++mlFrameCount;
	}

	//-----------------------------------------------------------------------

	VkCommandBuffer cVulkanDevice::SubmitFramePart()
	{
		if(mbFrameStarted==false) return BeginFrame();

		//No fence, the one signaled at the end of the frame covers all submits before it
		cVulkanFrame& frame = mvFrames[mlFrameIndex];
		SubmitCommandBuffer(frame, VK_NULL_HANDLE);

		return BeginNextCommandBuffer(frame);
	}

	//-----------------------------------------------------------------------

	VkCommandBuffer cVulkanDevice::FlushFrame()
	{
		if(mbFrameStarted==false) return BeginFrame();

		cVulkanFrame& frame = mvFrames[mlFrameIndex];
		SubmitCommandBuffer(frame, frame.mFence);

		//BeginFrame waits for the fence, so the GPU is idle for this frame when it returns
		mbFrameStarted = false;
		return BeginFrame();
	}

	//-----------------------------------------------------------------------

	bool cVulkanDevice::CreateMappedBuffer(	VkDeviceSize alSize, VkBufferUsageFlags aUsage, bool abReadBack,
											VkBuffer *apBuffer, void **apAllocation, void **apData)
	{
		VkBufferCreateInfo bufferInfo = {};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = alSize;
		bufferInfo.usage = aUsage;

		VmaAllocationCreateInfo allocInfo = {};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
		allocInfo.flags |= abReadBack ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
		allocInfo.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

		VmaAllocation allocation = NULL;
		VmaAllocationInfo mappedInfo;
		VkResult result = vmaCreateBuffer(mAllocator, &bufferInfo, &allocInfo, apBuffer, &allocation, &mappedInfo);
		if(result != VK_SUCCESS)
		{
			Error("Could not create Vulkan buffer of %d bytes (error %d)\n", (int)alSize, result);
			*apBuffer = VK_NULL_HANDLE;
			*apAllocation = NULL;
			*apData = NULL;
			return false;
		}

		*apAllocation = allocation;
		*apData = mappedInfo.pMappedData;
		return true;
	}

	bool cVulkanDevice::CreateDeviceBuffer(VkDeviceSize alSize, VkBufferUsageFlags aUsage, VkBuffer *apBuffer, void **apAllocation)
	{
		VkBufferCreateInfo bufferInfo = {};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = alSize;
		bufferInfo.usage = aUsage;

		VmaAllocationCreateInfo allocInfo = {};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO;

		VmaAllocation allocation = NULL;
		VkResult result = vmaCreateBuffer(mAllocator, &bufferInfo, &allocInfo, apBuffer, &allocation, NULL);
		if(result != VK_SUCCESS)
		{
			Error("Could not create device-local Vulkan buffer of %d bytes (error %d)\n", (int)alSize, result);
			*apBuffer = VK_NULL_HANDLE;
			*apAllocation = NULL;
			return false;
		}

		*apAllocation = allocation;
		return true;
	}

	//-----------------------------------------------------------------------

	VkDeviceAddress cVulkanDevice::GetBufferAddress(VkBuffer aBuffer)
	{
		if(aBuffer==VK_NULL_HANDLE || mbBufferDeviceAddress==false) return 0;

		VkBufferDeviceAddressInfo addressInfo = {};
		addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
		addressInfo.buffer = aBuffer;
		return vkGetBufferDeviceAddress(mDevice, &addressInfo);
	}

	void cVulkanDevice::DestroyBuffer(VkBuffer aBuffer, void *apAllocation)
	{
		if(aBuffer) vmaDestroyBuffer(mAllocator, aBuffer, (VmaAllocation)apAllocation);
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::DeferDelete(eVulkanDeferredType aType, unsigned long long alHandle, void *apAllocation)
	{
		if(alHandle == 0) return;

		cVulkanDeferredDelete del;
		del.mType = aType;
		del.mlHandle = alHandle;
		del.mpAllocation = apAllocation;

		//While recording, the current frame may use it. Outside a frame the last submitted one may, and its
		//deletes run when its slot comes around again (after its fence).
		int lSlot = mbFrameStarted ? mlFrameIndex : (mlFrameIndex + kVulkanMaxFramesInFlight - 1) % kVulkanMaxFramesInFlight;
		mvFrames[lSlot].mvDeletes.push_back(del);
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::RunDeletes(cVulkanFrame& aFrame)
	{
		for(size_t i=0; i<aFrame.mvDeletes.size(); ++i)
		{
			const cVulkanDeferredDelete& del = aFrame.mvDeletes[i];
			switch(del.mType)
			{
			case eVulkanDeferredType_Buffer:
				vmaDestroyBuffer(mAllocator, (VkBuffer)del.mlHandle, (VmaAllocation)del.mpAllocation); break;
			case eVulkanDeferredType_Image:
				vmaDestroyImage(mAllocator, (VkImage)del.mlHandle, (VmaAllocation)del.mpAllocation); break;
			case eVulkanDeferredType_ImageView:
				vkDestroyImageView(mDevice, (VkImageView)del.mlHandle, NULL); break;
			case eVulkanDeferredType_Pipeline:
				vkDestroyPipeline(mDevice, (VkPipeline)del.mlHandle, NULL); break;
			case eVulkanDeferredType_ShaderModule:
				vkDestroyShaderModule(mDevice, (VkShaderModule)del.mlHandle, NULL); break;
			case eVulkanDeferredType_QueryPool:
				vkDestroyQueryPool(mDevice, (VkQueryPool)del.mlHandle, NULL); break;
			case eVulkanDeferredType_AccelerationStructure:
				mpDestroyAccelerationStructure(mDevice, (VkAccelerationStructureKHR)del.mlHandle, NULL); break;
			}
		}
		aFrame.mvDeletes.clear();
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::ClearFrames()
	{
		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			mvFrames[i].mCommandPool = VK_NULL_HANDLE;
			mvFrames[i].mvCommandBuffers.clear();
			mvFrames[i].mlCommandBufferNum = 0;
			mvFrames[i].mFence = VK_NULL_HANDLE;
			mvFrames[i].mImageAvailable = VK_NULL_HANDLE;
			mvFrames[i].mRenderFinished = VK_NULL_HANDLE;
			mvFrames[i].mvDeletes.clear();
		}
	}

	//-----------------------------------------------------------------------

	VkCommandBuffer cVulkanDevice::BeginSingleTimeCommands()
	{
		VkCommandBufferAllocateInfo allocInfo = {};
		allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocInfo.commandPool = mUploadCommandPool;
		allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocInfo.commandBufferCount = 1;

		VkCommandBuffer cmd;
		vkAllocateCommandBuffers(mDevice, &allocInfo, &cmd);

		VkCommandBufferBeginInfo beginInfo = {};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer(cmd, &beginInfo);

		return cmd;
	}

	void cVulkanDevice::EndSingleTimeCommands(VkCommandBuffer aCommandBuffer)
	{
		vkEndCommandBuffer(aCommandBuffer);

		VkCommandBufferSubmitInfo cmdInfo = {};
		cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
		cmdInfo.commandBuffer = aCommandBuffer;

		VkSubmitInfo2 submitInfo = {};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
		submitInfo.commandBufferInfoCount = 1;
		submitInfo.pCommandBufferInfos = &cmdInfo;

		//A fence instead of a queue wait, so frames already in flight are not waited on.
		VkFenceCreateInfo fenceInfo = {};
		fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		VkFence fence;
		vkCreateFence(mDevice, &fenceInfo, NULL, &fence);

		vkQueueSubmit2(mQueue, 1, &submitInfo, fence);
		vkWaitForFences(mDevice, 1, &fence, VK_TRUE, UINT64_MAX);

		vkDestroyFence(mDevice, fence, NULL);
		vkFreeCommandBuffers(mDevice, mUploadCommandPool, 1, &aCommandBuffer);
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::WaitIdle()
	{
		if(mDevice) vkDeviceWaitIdle(mDevice);
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::TransitionImage(VkCommandBuffer aCmd, VkImage aImage, VkImageAspectFlags aAspect,
										VkImageLayout aOldLayout, VkImageLayout aNewLayout,
										VkPipelineStageFlags2 aSrcStage, VkAccessFlags2 aSrcAccess,
										VkPipelineStageFlags2 aDstStage, VkAccessFlags2 aDstAccess)
	{
		VkImageMemoryBarrier2 barrier = {};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		barrier.srcStageMask = aSrcStage;
		barrier.srcAccessMask = aSrcAccess;
		barrier.dstStageMask = aDstStage;
		barrier.dstAccessMask = aDstAccess;
		barrier.oldLayout = aOldLayout;
		barrier.newLayout = aNewLayout;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = aImage;
		barrier.subresourceRange.aspectMask = aAspect;
		barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
		barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

		VkDependencyInfo depInfo = {};
		depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		depInfo.imageMemoryBarrierCount = 1;
		depInfo.pImageMemoryBarriers = &barrier;

		vkCmdPipelineBarrier2(aCmd, &depInfo);
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::AddFullBarrier(VkCommandBuffer aCmd)
	{
		VkMemoryBarrier2 barrier = {};
		barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;	//Host for readbacks
		barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;

		VkDependencyInfo depInfo = {};
		depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		depInfo.memoryBarrierCount = 1;
		depInfo.pMemoryBarriers = &barrier;

		vkCmdPipelineBarrier2(aCmd, &depInfo);
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::AddComputeBarrier(VkCommandBuffer aCmd)
	{
		VkMemoryBarrier2 barrier = {};
		barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;

		VkDependencyInfo depInfo = {};
		depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		depInfo.memoryBarrierCount = 1;
		depInfo.pMemoryBarriers = &barrier;

		vkCmdPipelineBarrier2(aCmd, &depInfo);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanDevice::PickPhysicalDevice(VkSurfaceKHR aSurface)
	{
		unsigned int lCount=0;
		vkEnumeratePhysicalDevices(mInstance, &lCount, NULL);
		if(lCount==0)
		{
			Error("No Vulkan capable GPU found\n");
			return false;
		}
		std::vector<VkPhysicalDevice> vDevices(lCount);
		vkEnumeratePhysicalDevices(mInstance, &lCount, vDevices.data());

		////////////////////////////
		// Pick the best device that has Vulkan 1.3 and a graphics queue (that can present if needed)
		int lBestScore = -1;
		for(size_t i=0; i<vDevices.size(); ++i)
		{
			VkPhysicalDeviceProperties props;
			vkGetPhysicalDeviceProperties(vDevices[i], &props);
			if(props.apiVersion < VK_API_VERSION_1_3) continue;

			//Features the backend needs
			VkPhysicalDeviceVulkan12Features features12 = {};
			features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
			VkPhysicalDeviceVulkan13Features features13 = {};
			features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
			features13.pNext = &features12;
			VkPhysicalDeviceFeatures2 features = {};
			features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
			features.pNext = &features13;
			vkGetPhysicalDeviceFeatures2(vDevices[i], &features);
			if(features13.dynamicRendering==VK_FALSE || features13.synchronization2==VK_FALSE) continue;
			if(features13.shaderDemoteToHelperInvocation==VK_FALSE || features12.hostQueryReset==VK_FALSE) continue;
			if(features.features.textureCompressionBC==VK_FALSE || features.features.shaderClipDistance==VK_FALSE) continue;
			if(features.features.shaderStorageImageExtendedFormats==VK_FALSE) continue;

			//Push descriptors are used for all texture and uniform bindings
			unsigned int lExtCount=0;
			vkEnumerateDeviceExtensionProperties(vDevices[i], NULL, &lExtCount, NULL);
			std::vector<VkExtensionProperties> vExts(lExtCount);
			vkEnumerateDeviceExtensionProperties(vDevices[i], NULL, &lExtCount, vExts.data());
			bool bPushDescriptor = false;
			for(size_t j=0; j<vExts.size(); ++j)
			{
				if(strcmp(vExts[j].extensionName, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)==0) bPushDescriptor = true;
			}
			if(bPushDescriptor==false) continue;

			//Queue family
			unsigned int lFamilyCount=0;
			vkGetPhysicalDeviceQueueFamilyProperties(vDevices[i], &lFamilyCount, NULL);
			std::vector<VkQueueFamilyProperties> vFamilies(lFamilyCount);
			vkGetPhysicalDeviceQueueFamilyProperties(vDevices[i], &lFamilyCount, vFamilies.data());

			int lFamily = -1;
			for(unsigned int j=0; j<lFamilyCount; ++j)
			{
				if((vFamilies[j].queueFlags & VK_QUEUE_GRAPHICS_BIT)==0) continue;
				if(aSurface)
				{
					VkBool32 bPresent = VK_FALSE;
					vkGetPhysicalDeviceSurfaceSupportKHR(vDevices[i], j, aSurface, &bPresent);
					if(bPresent==VK_FALSE) continue;
				}
				lFamily = (int)j;
				break;
			}
			if(lFamily < 0) continue;

			int lScore = 1;
			if(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)		lScore = 3;
			else if(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)	lScore = 2;

			if(lScore > lBestScore)
			{
				lBestScore = lScore;
				mPhysicalDevice = vDevices[i];
				mlQueueFamily = (unsigned int)lFamily;
				mProperties = props;
			}
		}

		if(mPhysicalDevice == VK_NULL_HANDLE)
		{
			Error("No GPU with Vulkan 1.3 support found\n");
			return false;
		}

		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanDevice::CreateDevice(bool abPresent)
	{
		float fPriority = 1.0f;
		VkDeviceQueueCreateInfo queueInfo = {};
		queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		queueInfo.queueFamilyIndex = mlQueueFamily;
		queueInfo.queueCount = 1;
		queueInfo.pQueuePriorities = &fPriority;

		////////////////////////////
		// Features
		VkPhysicalDeviceFeatures supported;
		vkGetPhysicalDeviceFeatures(mPhysicalDevice, &supported);
		mbAnisotropy = supported.samplerAnisotropy==VK_TRUE;

		////////////////////////////
		// Optional hardware ray tracing, used by the lighting when the GPU supports it
		unsigned int lExtCount = 0;
		vkEnumerateDeviceExtensionProperties(mPhysicalDevice, NULL, &lExtCount, NULL);
		std::vector<VkExtensionProperties> vAvailExts(lExtCount);
		vkEnumerateDeviceExtensionProperties(mPhysicalDevice, NULL, &lExtCount, vAvailExts.data());

		bool bHasAccelExt = false, bHasRayQueryExt = false, bHasDeferredExt = false;
		for(size_t i=0; i<vAvailExts.size(); ++i)
		{
			if(strcmp(vAvailExts[i].extensionName, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME)==0) bHasAccelExt = true;
			if(strcmp(vAvailExts[i].extensionName, VK_KHR_RAY_QUERY_EXTENSION_NAME)==0) bHasRayQueryExt = true;
			if(strcmp(vAvailExts[i].extensionName, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)==0) bHasDeferredExt = true;
		}

		VkPhysicalDeviceVulkan12Features query12 = {};
		query12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
		VkPhysicalDeviceAccelerationStructureFeaturesKHR queryAS = {};
		queryAS.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
		VkPhysicalDeviceRayQueryFeaturesKHR queryRQ = {};
		queryRQ.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
		query12.pNext = &queryAS;
		queryAS.pNext = &queryRQ;
		VkPhysicalDeviceFeatures2 queryFeatures = {};
		queryFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		queryFeatures.pNext = &query12;
		vkGetPhysicalDeviceFeatures2(mPhysicalDevice, &queryFeatures);

		mbBufferDeviceAddress = query12.bufferDeviceAddress==VK_TRUE;
		mbRayQuery = bHasAccelExt && bHasRayQueryExt && bHasDeferredExt &&
					mbBufferDeviceAddress && queryAS.accelerationStructure==VK_TRUE &&
					queryRQ.rayQuery==VK_TRUE && supported.shaderInt64==VK_TRUE;

		VkPhysicalDeviceAccelerationStructureFeaturesKHR accelFeatures = {};
		accelFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
		accelFeatures.accelerationStructure = VK_TRUE;
		VkPhysicalDeviceRayQueryFeaturesKHR rayQueryFeatures = {};
		rayQueryFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
		rayQueryFeatures.rayQuery = VK_TRUE;

		VkPhysicalDeviceVulkan12Features features12 = {};
		features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
		features12.hostQueryReset = VK_TRUE;	//Occlusion queries are reset by the CPU
		features12.bufferDeviceAddress = mbBufferDeviceAddress ? VK_TRUE : VK_FALSE;
		if(mbRayQuery)
		{
			features12.pNext = &accelFeatures;
			accelFeatures.pNext = &rayQueryFeatures;
		}

		VkPhysicalDeviceVulkan13Features features13 = {};
		features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
		features13.pNext = &features12;
		features13.dynamicRendering = VK_TRUE;
		features13.synchronization2 = VK_TRUE;
		features13.shaderDemoteToHelperInvocation = VK_TRUE;	//What discard is compiled to

		VkPhysicalDeviceFeatures2 features = {};
		features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		features.pNext = &features13;
		features.features.textureCompressionBC = VK_TRUE;
		features.features.shaderClipDistance = VK_TRUE;
		features.features.shaderStorageImageExtendedFormats = VK_TRUE;	//Two channel images in compute shaders
		features.features.samplerAnisotropy = supported.samplerAnisotropy;
		features.features.fillModeNonSolid = supported.fillModeNonSolid;
		features.features.depthBiasClamp = supported.depthBiasClamp;
		features.features.occlusionQueryPrecise = supported.occlusionQueryPrecise;
		features.features.shaderInt64 = mbRayQuery ? VK_TRUE : VK_FALSE;
		mbOcclusionQueryPrecise = supported.occlusionQueryPrecise==VK_TRUE;

		////////////////////////////
		// Extensions, swap chain only when presenting to a window (it needs the instance surface extensions)
		std::vector<const char*> vExtensions;
		vExtensions.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
		if(abPresent) vExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
		if(mbRayQuery)
		{
			vExtensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
			vExtensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
			vExtensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
		}

		VkDeviceCreateInfo createInfo = {};
		createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		createInfo.pNext = &features;
		createInfo.queueCreateInfoCount = 1;
		createInfo.pQueueCreateInfos = &queueInfo;
		createInfo.enabledExtensionCount = (unsigned int)vExtensions.size();
		createInfo.ppEnabledExtensionNames = vExtensions.data();

		VkResult result = vkCreateDevice(mPhysicalDevice, &createInfo, NULL, &mDevice);
		if(result != VK_SUCCESS)
		{
			Error("Could not create Vulkan device (error %d)\n", result);
			return false;
		}

		vkGetDeviceQueue(mDevice, mlQueueFamily, 0, &mQueue);
		mpCmdPushDescriptorSet = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(mDevice, "vkCmdPushDescriptorSetKHR");
		mpDestroyAccelerationStructure = (PFN_vkDestroyAccelerationStructureKHR)vkGetDeviceProcAddr(mDevice, "vkDestroyAccelerationStructureKHR");

		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanDevice::CreateFrames()
	{
		VkCommandPoolCreateInfo poolInfo = {};
		poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		poolInfo.queueFamilyIndex = mlQueueFamily;

		//Fences start signaled so the first BeginFrame does not wait
		VkFenceCreateInfo fenceInfo = {};
		fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

		VkSemaphoreCreateInfo semaphoreInfo = {};
		semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			cVulkanFrame& frame = mvFrames[i];

			if(vkCreateCommandPool(mDevice, &poolInfo, NULL, &frame.mCommandPool) != VK_SUCCESS) return false;
			if(vkCreateFence(mDevice, &fenceInfo, NULL, &frame.mFence) != VK_SUCCESS) return false;
			if(vkCreateSemaphore(mDevice, &semaphoreInfo, NULL, &frame.mImageAvailable) != VK_SUCCESS) return false;
			if(vkCreateSemaphore(mDevice, &semaphoreInfo, NULL, &frame.mRenderFinished) != VK_SUCCESS) return false;
		}

		//Upload pool, command buffers are short lived
		poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
		if(vkCreateCommandPool(mDevice, &poolInfo, NULL, &mUploadCommandPool) != VK_SUCCESS) return false;

		return true;
	}

	//-----------------------------------------------------------------------

	VkCommandBuffer cVulkanDevice::BeginNextCommandBuffer(cVulkanFrame& aFrame)
	{
		if(aFrame.mlCommandBufferNum >= (int)aFrame.mvCommandBuffers.size())
		{
			VkCommandBufferAllocateInfo allocInfo = {};
			allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			allocInfo.commandPool = aFrame.mCommandPool;
			allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			allocInfo.commandBufferCount = 1;

			VkCommandBuffer newBuffer = VK_NULL_HANDLE;
			VkResult result = vkAllocateCommandBuffers(mDevice, &allocInfo, &newBuffer);
			if(result != VK_SUCCESS) FatalError("Could not allocate Vulkan command buffer (error %d)\n", result);
			aFrame.mvCommandBuffers.push_back(newBuffer);
		}

		VkCommandBuffer cmd = aFrame.mvCommandBuffers[aFrame.mlCommandBufferNum];
		++aFrame.mlCommandBufferNum;

		VkCommandBufferBeginInfo beginInfo = {};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer(cmd, &beginInfo);

		return cmd;
	}

	//-----------------------------------------------------------------------

	void cVulkanDevice::SubmitCommandBuffer(cVulkanFrame& aFrame, VkFence aFence, VkSemaphore aWaitSemaphore,
											VkPipelineStageFlags2 aWaitStage, VkSemaphore aSignalSemaphore)
	{
		VkCommandBuffer cmd = aFrame.mvCommandBuffers[aFrame.mlCommandBufferNum-1];
		vkEndCommandBuffer(cmd);

		VkCommandBufferSubmitInfo cmdInfo = {};
		cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
		cmdInfo.commandBuffer = cmd;

		VkSemaphoreSubmitInfo waitInfo = {};
		waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
		waitInfo.semaphore = aWaitSemaphore;
		waitInfo.stageMask = aWaitStage;

		VkSemaphoreSubmitInfo signalInfo = {};
		signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
		signalInfo.semaphore = aSignalSemaphore;
		signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

		VkSubmitInfo2 submitInfo = {};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
		submitInfo.commandBufferInfoCount = 1;
		submitInfo.pCommandBufferInfos = &cmdInfo;
		submitInfo.waitSemaphoreInfoCount = aWaitSemaphore ? 1 : 0;
		submitInfo.pWaitSemaphoreInfos = &waitInfo;
		submitInfo.signalSemaphoreInfoCount = aSignalSemaphore ? 1 : 0;
		submitInfo.pSignalSemaphoreInfos = &signalInfo;

		VkResult result = vkQueueSubmit2(mQueue, 1, &submitInfo, aFence);
		if(result != VK_SUCCESS) Error("Vulkan submit failed (error %d)\n", result);
		++mlSubmitCount;
	}

	//-----------------------------------------------------------------------

	VKAPI_ATTR VkBool32 VKAPI_CALL cVulkanDevice::DebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT aSeverity,
																VkDebugUtilsMessageTypeFlagsEXT aType,
																const VkDebugUtilsMessengerCallbackDataEXT* apData,
																void* apUserData)
	{
		cVulkanDevice *pDevice = (cVulkanDevice*)apUserData;

		if(aSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
		{
			++pDevice->mlValidationErrors;
			Error("Vulkan: %s\n", apData->pMessage);
		}
		else
		{
			Warning("Vulkan: %s\n", apData->pMessage);
		}

		return VK_FALSE;
	}

	//-----------------------------------------------------------------------

}
