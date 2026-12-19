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

#include "impl/vulkan/VulkanCompute.h"

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanShaderCompiler.h"

#include "system/LowLevelSystem.h"

#include <string.h>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanComputeBinding::cVulkanComputeBinding(unsigned int alBinding, VkDescriptorType aType)
	{
		mlBinding = alBinding;
		mType = aType;
	}

	//-----------------------------------------------------------------------

	cVulkanComputeResources::cVulkanComputeResources()
	{
		memset(mvBuffers, 0, sizeof(mvBuffers));
		memset(mvImages, 0, sizeof(mvImages));
		memset(mvStructures, 0, sizeof(mvStructures));
	}

	//-----------------------------------------------------------------------

	cVulkanCompute::cVulkanCompute()
	{
		mpDevice = NULL;
		mDescriptorSetLayout = VK_NULL_HANDLE;
		mPipelineLayout = VK_NULL_HANDLE;
		mPipeline = VK_NULL_HANDLE;
		mlPushConstantSize = 0;
		mbCreated = false;
	}

	cVulkanCompute::~cVulkanCompute()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cVulkanComputeResources::SetBuffer(unsigned int alBinding, VkBuffer aBuffer, VkDeviceSize alOffset, VkDeviceSize alSize)
	{
		mvBuffers[alBinding].buffer = aBuffer;
		mvBuffers[alBinding].offset = alOffset;
		mvBuffers[alBinding].range = alSize;
	}

	void cVulkanComputeResources::SetImage(unsigned int alBinding, VkImageView aView, VkSampler aSampler)
	{
		mvImages[alBinding].imageView = aView;
		mvImages[alBinding].sampler = aSampler;
		mvImages[alBinding].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
	}

	void cVulkanComputeResources::SetAccelerationStructure(unsigned int alBinding, VkAccelerationStructureKHR aStructure)
	{
		mvStructures[alBinding] = aStructure;
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::Create(	cVulkanDevice *apDevice, cVulkanShaderCompiler *apCompiler,
									const tString& asSource, const tString& asName,
									const cVulkanComputeBinding *apBindings, int alBindingCount,
									unsigned int alPushConstantSize)
	{
		Destroy();

		if(apDevice==NULL || apCompiler==NULL) return false;
		mpDevice = apDevice;
		VkDevice device = apDevice->GetDevice();

		////////////////////////////
		// Compile
		tSpirvVec vSpirv;
		tString sError;
		if(apCompiler->CompileCompute(asSource, asName, vSpirv, &sError)==false)
		{
			Error("Could not compile compute shader '%s':\n%s\n", asName.c_str(), sError.c_str());
			return false;
		}

		VkShaderModuleCreateInfo moduleInfo = {};
		moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		moduleInfo.codeSize = vSpirv.size() * sizeof(unsigned int);
		moduleInfo.pCode = &vSpirv[0];
		VkShaderModule shaderModule = VK_NULL_HANDLE;
		if(vkCreateShaderModule(device, &moduleInfo, NULL, &shaderModule) != VK_SUCCESS)
		{
			Error("Could not create compute shader module '%s'\n", asName.c_str());
			return false;
		}

		////////////////////////////
		// Descriptor set layout
		mvBindings.clear();
		for(int i=0; i<alBindingCount; ++i) mvBindings.push_back(apBindings[i]);

		std::vector<VkDescriptorSetLayoutBinding> vLayoutBindings;
		vLayoutBindings.reserve(mvBindings.size());
		for(size_t i=0; i<mvBindings.size(); ++i)
		{
			VkDescriptorSetLayoutBinding layoutBinding = {};
			layoutBinding.binding = mvBindings[i].mlBinding;
			layoutBinding.descriptorType = mvBindings[i].mType;
			layoutBinding.descriptorCount = 1;
			layoutBinding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
			vLayoutBindings.push_back(layoutBinding);
		}

		VkDescriptorSetLayoutCreateInfo setInfo = {};
		setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		setInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
		setInfo.bindingCount = (unsigned int)vLayoutBindings.size();
		setInfo.pBindings = vLayoutBindings.empty() ? NULL : vLayoutBindings.data();
		if(vkCreateDescriptorSetLayout(device, &setInfo, NULL, &mDescriptorSetLayout) != VK_SUCCESS)
		{
			Error("Could not create compute descriptor set layout '%s'\n", asName.c_str());
			vkDestroyShaderModule(device, shaderModule, NULL);
			mDescriptorSetLayout = VK_NULL_HANDLE;
			return false;
		}

		////////////////////////////
		// Pipeline layout
		VkPushConstantRange pushRange = {};
		pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		pushRange.offset = 0;
		pushRange.size = alPushConstantSize;

		VkPipelineLayoutCreateInfo layoutInfo = {};
		layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		layoutInfo.setLayoutCount = 1;
		layoutInfo.pSetLayouts = &mDescriptorSetLayout;
		if(alPushConstantSize > 0)
		{
			layoutInfo.pushConstantRangeCount = 1;
			layoutInfo.pPushConstantRanges = &pushRange;
		}
		if(vkCreatePipelineLayout(device, &layoutInfo, NULL, &mPipelineLayout) != VK_SUCCESS)
		{
			Error("Could not create compute pipeline layout '%s'\n", asName.c_str());
			vkDestroyDescriptorSetLayout(device, mDescriptorSetLayout, NULL);
			mDescriptorSetLayout = VK_NULL_HANDLE;
			vkDestroyShaderModule(device, shaderModule, NULL);
			return false;
		}
		mlPushConstantSize = alPushConstantSize;

		////////////////////////////
		// Pipeline
		VkComputePipelineCreateInfo pipelineInfo = {};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		pipelineInfo.stage.module = shaderModule;
		pipelineInfo.stage.pName = "main";
		pipelineInfo.layout = mPipelineLayout;
		VkResult result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, NULL, &mPipeline);
		vkDestroyShaderModule(device, shaderModule, NULL);
		if(result != VK_SUCCESS)
		{
			Error("Could not create compute pipeline '%s' (error %d)\n", asName.c_str(), result);
			vkDestroyPipelineLayout(device, mPipelineLayout, NULL);
			mPipelineLayout = VK_NULL_HANDLE;
			vkDestroyDescriptorSetLayout(device, mDescriptorSetLayout, NULL);
			mDescriptorSetLayout = VK_NULL_HANDLE;
			return false;
		}

		mbCreated = true;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanCompute::Destroy()
	{
		if(mpDevice)
		{
			VkDevice device = mpDevice->GetDevice();
			if(device)
			{
				if(mPipeline) vkDestroyPipeline(device, mPipeline, NULL);
				if(mPipelineLayout) vkDestroyPipelineLayout(device, mPipelineLayout, NULL);
				if(mDescriptorSetLayout) vkDestroyDescriptorSetLayout(device, mDescriptorSetLayout, NULL);
			}
		}
		mPipeline = VK_NULL_HANDLE;
		mPipelineLayout = VK_NULL_HANDLE;
		mDescriptorSetLayout = VK_NULL_HANDLE;
		mpDevice = NULL;
		mbCreated = false;
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::DispatchBuffers(	VkCommandBuffer aCmd, const VkDescriptorBufferInfo *apBuffers, int alBufferCount,
											const void *apPushConstants, unsigned int alPushSize,
											unsigned int alGroupX, unsigned int alGroupY, unsigned int alGroupZ)
	{
		if(mbCreated==false || mpDevice==NULL) return false;
		if(alBufferCount != (int)mvBindings.size()) return false;

		std::vector<VkWriteDescriptorSet> vWrites(mvBindings.size());
		for(size_t i=0; i<mvBindings.size(); ++i)
		{
			VkWriteDescriptorSet &write = vWrites[i];
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstBinding = mvBindings[i].mlBinding;
			write.descriptorCount = 1;
			write.descriptorType = mvBindings[i].mType;
			write.pBufferInfo = &apBuffers[i];
		}

		return Dispatch(aCmd, vWrites.empty() ? NULL : vWrites.data(), (int)vWrites.size(),
						apPushConstants, alPushSize, alGroupX, alGroupY, alGroupZ);
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::Dispatch(	VkCommandBuffer aCmd, const VkWriteDescriptorSet *apWrites, int alWriteCount,
									const void *apPushConstants, unsigned int alPushSize,
									unsigned int alGroupX, unsigned int alGroupY, unsigned int alGroupZ)
	{
		if(mbCreated==false || mpDevice==NULL) return false;
		if(mlPushConstantSize > 0 && alPushSize > mlPushConstantSize) return false;

		PFN_vkCmdPushDescriptorSetKHR pPushDescriptorSet = mpDevice->GetCmdPushDescriptorSet();
		if(pPushDescriptorSet==NULL) return false;

		vkCmdBindPipeline(aCmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline);
		if(alWriteCount > 0)
		{
			pPushDescriptorSet(aCmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipelineLayout, 0,
								(unsigned int)alWriteCount, apWrites);
		}
		if(mlPushConstantSize > 0 && alPushSize > 0)
		{
			vkCmdPushConstants(aCmd, mPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, alPushSize, apPushConstants);
		}
		vkCmdDispatch(aCmd, alGroupX, alGroupY, alGroupZ);
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::Dispatch(	VkCommandBuffer aCmd, const cVulkanComputeResources& aResources,
									unsigned int alGroupX, unsigned int alGroupY, unsigned int alGroupZ)
	{
		VkWriteDescriptorSet vWrites[cVulkanComputeResources::klMaxBindings] = {};
		VkWriteDescriptorSetAccelerationStructureKHR structureWrite = {};
		for(size_t i=0; i<mvBindings.size(); ++i)
		{
			const unsigned int lBinding = mvBindings[i].mlBinding;
			VkWriteDescriptorSet& write = vWrites[i];
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstBinding = lBinding;
			write.descriptorCount = 1;
			write.descriptorType = mvBindings[i].mType;
			write.pBufferInfo = &aResources.mvBuffers[lBinding];
			write.pImageInfo = &aResources.mvImages[lBinding];
			if(write.descriptorType == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
			{
				structureWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
				structureWrite.accelerationStructureCount = 1;
				structureWrite.pAccelerationStructures = &aResources.mvStructures[lBinding];
				write.pNext = &structureWrite;
			}
		}
		return Dispatch(aCmd, vWrites, (int)mvBindings.size(), NULL, 0, alGroupX, alGroupY, alGroupZ);
	}

	//-----------------------------------------------------------------------

}
