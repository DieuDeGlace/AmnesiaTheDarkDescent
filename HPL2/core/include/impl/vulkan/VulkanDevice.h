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

#ifndef HPL_VULKAN_DEVICE_H
#define HPL_VULKAN_DEVICE_H

#include <vulkan/vulkan.h>
#include <vector>

//Forward declare the allocator so VMA is only included where it is used
struct VmaAllocator_T;
typedef VmaAllocator_T* VmaAllocator;

namespace hpl {

	//-----------------------------------------

	#define kVulkanMaxFramesInFlight 2

	//-----------------------------------------

	class cVulkanDeviceSettings
	{
	public:
		cVulkanDeviceSettings() : mbValidation(false), mSurface(VK_NULL_HANDLE) {}

		bool mbValidation;		//Use the Khronos validation layer (needs the Vulkan SDK installed)
		VkSurfaceKHR mSurface;	//Surface the device must be able to present to, NULL for offscreen only
	};

	//-----------------------------------------

	enum eVulkanDeferredType
	{
		eVulkanDeferredType_Buffer,
		eVulkanDeferredType_Image,
		eVulkanDeferredType_ImageView,
		eVulkanDeferredType_Pipeline,
		eVulkanDeferredType_ShaderModule,
		eVulkanDeferredType_QueryPool,
		eVulkanDeferredType_AccelerationStructure,
	};

	class cVulkanDeferredDelete
	{
	public:
		eVulkanDeferredType mType;
		unsigned long long mlHandle;
		void *mpAllocation;		//VmaAllocation for buffers and images
	};

	//-----------------------------------------

	class cVulkanFrame
	{
	public:
		VkCommandPool mCommandPool;
		std::vector<VkCommandBuffer> mvCommandBuffers;	//One for each submit in the frame, reused the next time around
		int mlCommandBufferNum;							//Number of them used so far
		VkFence mFence;					//Signaled when the GPU is done with this frame
		VkSemaphore mImageAvailable;	//Swap chain image acquired
		VkSemaphore mRenderFinished;	//Rendering done, ok to present
		std::vector<cVulkanDeferredDelete> mvDeletes;	//Destroyed once the GPU is done with the frame
	};

	//-----------------------------------------

	class cVulkanDevice
	{
	public:
		cVulkanDevice();
		~cVulkanDevice();

		/**
		 * Creates the instance. Done before Init so a window surface can be created with it.
		 * \param avExtensions instance extensions needed by the window system (from SDL), may be empty.
		 */
		bool CreateInstance(const std::vector<const char*>& avExtensions, bool abValidation);
		bool Init(const cVulkanDeviceSettings& aSettings);
		void Destroy();

		/**
		 * Waits until the GPU is done with the oldest frame and starts recording a new one.
		 * Returns the command buffer to record into.
		 */
		VkCommandBuffer BeginFrame();
		/**
		 * Submits the frame. The semaphores are only used when presenting to a swap chain.
		 */
		void EndFrame(VkSemaphore aWaitSemaphore=VK_NULL_HANDLE, VkPipelineStageFlags2 aWaitStage=0,
						VkSemaphore aSignalSemaphore=VK_NULL_HANDLE);

		cVulkanFrame* GetCurrentFrame(){ return &mvFrames[mlFrameIndex];}
		int GetCurrentFrameIndex(){ return mlFrameIndex;}
		unsigned int GetFrameCount(){ return mlFrameCount;}

		/**
		 * Records and submits commands right away, then waits for them. Used for uploads.
		 */
		VkCommandBuffer BeginSingleTimeCommands();
		void EndSingleTimeCommands(VkCommandBuffer aCommandBuffer);

		void WaitIdle();

		VkInstance GetInstance(){ return mInstance;}
		VkPhysicalDevice GetPhysicalDevice(){ return mPhysicalDevice;}
		VkDevice GetDevice(){ return mDevice;}
		VkQueue GetQueue(){ return mQueue;}
		unsigned int GetQueueFamily(){ return mlQueueFamily;}
		VmaAllocator GetAllocator(){ return mAllocator;}
		const VkPhysicalDeviceProperties& GetProperties(){ return mProperties;}

		int GetValidationErrorCount(){ return mlValidationErrors;}

		bool GetAnisotropySupported(){ return mbAnisotropy;}
		bool GetOcclusionQueryPreciseSupported(){ return mbOcclusionQueryPrecise;}
		bool GetRayQuerySupported(){ return mbRayQuery;}
		bool GetBufferDeviceAddressSupported(){ return mbBufferDeviceAddress;}
		PFN_vkCmdPushDescriptorSetKHR GetCmdPushDescriptorSet(){ return mpCmdPushDescriptorSet;}

		/**
		 * Submits the commands recorded so far in this frame without waiting, so the GPU can start on them.
		 * Returns the command buffer to continue recording into.
		 */
		VkCommandBuffer SubmitFramePart();
		/**
		 * Same as SubmitFramePart, but waits until the GPU is done. Used when the CPU needs results mid frame (readbacks).
		 */
		VkCommandBuffer FlushFrame();
		bool IsFrameStarted(){ return mbFrameStarted;}
		/**
		 * Incremented each time commands are submitted (frame end or flush). Used to know if recorded work has reached the GPU.
		 */
		unsigned long long GetSubmitCount(){ return mlSubmitCount;}

		/**
		 * Creates a buffer the CPU can access directly (always mapped, no flushing needed).
		 * \param abReadBack if the CPU reads from it, else it is only written to.
		 */
		bool CreateMappedBuffer(VkDeviceSize alSize, VkBufferUsageFlags aUsage, bool abReadBack,
								VkBuffer *apBuffer, void **apAllocation, void **apData);

		/**
		 * Creates a device-local buffer the CPU never maps (acceleration structures, scratch space).
		 */
		bool CreateDeviceBuffer(VkDeviceSize alSize, VkBufferUsageFlags aUsage, VkBuffer *apBuffer, void **apAllocation);

		/**
		 * Device address of a buffer created with VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0 if unavailable.
		 */
		VkDeviceAddress GetBufferAddress(VkBuffer aBuffer);
		/**
		 * Destroys a buffer right away, the GPU must be done with it.
		 */
		void DestroyBuffer(VkBuffer aBuffer, void *apAllocation);

		/**
		 * Destroys an object once the GPU can no longer be using it.
		 */
		void DeferDelete(eVulkanDeferredType aType, unsigned long long alHandle, void *apAllocation=NULL);

		/**
		 * Adds an image layout transition to the command buffer.
		 */
		static void TransitionImage(VkCommandBuffer aCmd, VkImage aImage, VkImageAspectFlags aAspect,
									VkImageLayout aOldLayout, VkImageLayout aNewLayout,
									VkPipelineStageFlags2 aSrcStage, VkAccessFlags2 aSrcAccess,
									VkPipelineStageFlags2 aDstStage, VkAccessFlags2 aDstAccess);
		/**
		 * Makes all writes before this visible to everything after. Not allowed while rendering.
		 */
		static void AddFullBarrier(VkCommandBuffer aCmd);
		/**
		 * Makes what compute shaders have written visible to the compute shaders after. Cheaper than a full barrier.
		 */
		static void AddComputeBarrier(VkCommandBuffer aCmd);

	private:
		bool PickPhysicalDevice(VkSurfaceKHR aSurface);
		bool CreateDevice(bool abPresent);
		bool CreateFrames();
		VkCommandBuffer BeginNextCommandBuffer(cVulkanFrame& aFrame);
		void SubmitCommandBuffer(cVulkanFrame& aFrame, VkFence aFence, VkSemaphore aWaitSemaphore=VK_NULL_HANDLE,
								 VkPipelineStageFlags2 aWaitStage=0, VkSemaphore aSignalSemaphore=VK_NULL_HANDLE);
		void RunDeletes(cVulkanFrame& aFrame);
		void ClearFrames();

		static VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT aSeverity,
															VkDebugUtilsMessageTypeFlagsEXT aType,
															const VkDebugUtilsMessengerCallbackDataEXT* apData,
															void* apUserData);

		VkInstance mInstance;
		VkDebugUtilsMessengerEXT mDebugMessenger;
		VkPhysicalDevice mPhysicalDevice;
		VkPhysicalDeviceProperties mProperties;
		VkDevice mDevice;
		VkQueue mQueue;
		unsigned int mlQueueFamily;
		VmaAllocator mAllocator;

		VkCommandPool mUploadCommandPool;

		cVulkanFrame mvFrames[kVulkanMaxFramesInFlight];
		int mlFrameIndex;
		unsigned int mlFrameCount;
		bool mbFrameStarted;
		unsigned long long mlSubmitCount;

		bool mbValidation;
		int mlValidationErrors;

		bool mbAnisotropy;
		bool mbOcclusionQueryPrecise;
		bool mbRayQuery;			//Hardware ray tracing (VK_KHR_acceleration_structure + VK_KHR_ray_query)
		bool mbBufferDeviceAddress;
		PFN_vkDestroyAccelerationStructureKHR mpDestroyAccelerationStructure;
		PFN_vkCmdPushDescriptorSetKHR mpCmdPushDescriptorSet;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_DEVICE_H
