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

#ifndef HPL_VULKAN_GPU_PROGRAM_H
#define HPL_VULKAN_GPU_PROGRAM_H

#include <vulkan/vulkan.h>

#include "system/SystemTypes.h"
#include "math/MathTypes.h"
#include "graphics/GpuShader.h"
#include "graphics/GpuProgram.h"
#include "impl/vulkan/VulkanShaderTranslator.h"
#include "impl/vulkan/VulkanShaderCompiler.h"

namespace hpl {

	//-----------------------------------------

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	class cVulkanShader : public iGpuShader
	{
	public:
		cVulkanShader(const tString& asName, eGpuShaderType aType, cLowLevelGraphicsVulkan *apGfx);
		~cVulkanShader();

		bool Reload(){ return false;}
		void Unload(){}
		void Destroy(){}

		bool SamplerNeedsTextureUnitSetup(){ return true;}

		bool CreateFromFile(const tWString& asFile, const tString& asEntry="main", bool abPrintInfoIfFail=true);
		bool CreateFromString(const char *apStringData, const tString& asEntry="main", bool abPrintInfoIfFail=true);

		/// Vulkan specific ///////////

		const cVulkanShaderTranslation& GetTranslation(){ return mTranslation;}
		const tString& GetSource(){ return msSource;}
		VkShaderModule GetModule(){ return mModule;}

	private:
		void LogShaderCode(const tString& asCode);

		cLowLevelGraphicsVulkan *mpGfx;
		tString msSource;
		cVulkanShaderTranslation mTranslation;
		VkShaderModule mModule;
	};

	//-----------------------------------------

	class cVulkanProgramVar
	{
	public:
		tString msName;
		int mlSampler[2];		//Index in the stage's samplers, -1 if not a sampler there
		int mlUniform[2];		//Index in the stage's uniforms, -1 if not a uniform there
	};

	//-----------------------------------------

	class cVulkanProgram : public iGpuProgram
	{
	public:
		cVulkanProgram(const tString& asName, cLowLevelGraphicsVulkan *apGfx);
		~cVulkanProgram();

		bool Link();
		void Bind();
		void UnBind();

		bool CanAccessAPIMatrix(){ return true;}

		bool SetSamplerToUnit(const tString& asSamplerName, int alUnit);

		int GetVariableId(const tString& asName);
		bool GetVariableAsId(const tString& asName, int alId);

		bool SetInt(int alVarId, int alX);
		bool SetFloat(int alVarId, float afX);
		bool SetVec2f(int alVarId, float afX,float afY);
		bool SetVec3f(int alVarId, float afX,float afY,float afZ);
		bool SetVec4f(int alVarId, float afX,float afY,float afZ, float afW);
		bool SetMatrixf(int alVarId, const cMatrixf& aMtx);
		bool SetMatrixf(int alVarId, eGpuShaderMatrix aType, eGpuShaderMatrixOp aOp);

		/// Vulkan specific ///////////

		unsigned int GetId(){ return mlId;}
		bool IsLinked(){ return mbLinked;}

		VkShaderModule GetModule(eGpuShaderType aType){ return mvModule[aType];}
		const cVulkanShaderTranslation* GetTranslation(eGpuShaderType aType){ return mvTranslation[aType];}
		unsigned int GetAttributeMask();

		/**
		 * Uniform block data of a stage, the backend fills in the built-ins before uploading.
		 */
		std::vector<unsigned char>& GetUniformData(eGpuShaderType aType){ return mvUniformData[aType];}

		/**
		 * Texture unit each sampler of a stage reads from.
		 */
		const std::vector<int>& GetSamplerUnits(eGpuShaderType aType){ return mvSamplerUnits[aType];}

	private:
		bool FindVar(const tString& asName, cVulkanProgramVar *apVar);
		bool SetValues(int alVarId, const float *apValues, int alCount, bool abInt);
		void WriteUniform(eGpuShaderType aStage, int alUniform, const float *apValues, int alCount, bool abInt);

		cLowLevelGraphicsVulkan *mpGfx;
		unsigned int mlId;
		bool mbLinked;

		VkShaderModule mvModule[2];
		VkShaderModule mRelinkedVertexModule;		//Own vertex module when outputs had to be added
		cVulkanShaderTranslation mRelinkedVertexTranslation;
		const cVulkanShaderTranslation* mvTranslation[2];

		std::vector<unsigned char> mvUniformData[2];
		std::vector<int> mvSamplerUnits[2];
		std::vector<cVulkanProgramVar> mvVars;
		std::vector<bool> mvVarValid;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_GPU_PROGRAM_H
