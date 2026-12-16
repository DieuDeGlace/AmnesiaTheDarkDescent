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

#include "impl/vulkan/VulkanGpuProgram.h"
#include "impl/vulkan/LowLevelGraphicsVulkan.h"

#include "system/LowLevelSystem.h"
#include "system/String.h"
#include "system/Platform.h"

#include <cstring>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// SHADER
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static VkShaderModule CreateModule(VkDevice aDevice, const tSpirvVec& avSpirv)
	{
		VkShaderModuleCreateInfo createInfo = {};
		createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		createInfo.codeSize = avSpirv.size()*4;
		createInfo.pCode = &avSpirv[0];

		VkShaderModule module = VK_NULL_HANDLE;
		if(vkCreateShaderModule(aDevice, &createInfo, NULL, &module) != VK_SUCCESS) return VK_NULL_HANDLE;
		return module;
	}

	//-----------------------------------------------------------------------

	cVulkanShader::cVulkanShader(const tString& asName, eGpuShaderType aType, cLowLevelGraphicsVulkan *apGfx)
		: iGpuShader(asName, _W(""), aType, eGpuProgramFormat_GLSL)
	{
		mpGfx = apGfx;
		mModule = VK_NULL_HANDLE;
	}

	cVulkanShader::~cVulkanShader()
	{
		mpGfx->GetDevice()->DeferDelete(eVulkanDeferredType_ShaderModule, (unsigned long long)mModule);
	}

	//-----------------------------------------------------------------------

	bool cVulkanShader::CreateFromFile(const tWString &asFile, const tString &asEntry, bool abPrintInfoIfFail)
	{
		FILE *pFile = cPlatform::OpenFile(asFile, _W("rb"));
		if(pFile == NULL)
		{
			Error("Could not open file %ls\n", asFile.c_str());
			return false;
		}
		SetFullPath(asFile);

		fseek(pFile,0,SEEK_END);
		int lFileSize = ftell(pFile);
		rewind(pFile);

		tString sData;
		sData.resize(lFileSize);
		if(lFileSize > 0) fread(&sData[0], 1, lFileSize, pFile);
		fclose(pFile);

		return CreateFromString(sData.c_str(), asEntry, abPrintInfoIfFail);
	}

	//-----------------------------------------------------------------------

	bool cVulkanShader::CreateFromString(const char *apStringData, const tString& asEntry, bool abPrintInfoIfFail)
	{
		msSource = apStringData;

		tString sError;
		if(cVulkanShaderTranslator::Translate(msSource, mShaderType, mpGfx->GetVaryingRegistry(), NULL, &mTranslation, &sError)==false)
		{
			if(abPrintInfoIfFail)
			{
				Error("Failed to translate shader '%s' for Vulkan: %s\n", cString::To8Char(GetFullPath()).c_str(), sError.c_str());
				LogShaderCode(msSource);
			}
			return false;
		}

		tSpirvVec vSpirv;
		tString sName = msName != "" ? msName : cString::To8Char(GetFullPath());
		if(mpGfx->GetShaderCompiler()->Compile(mTranslation.msSource, mShaderType, sName, vSpirv, &sError)==false)
		{
			if(abPrintInfoIfFail)
			{
				Error("Failed to compile GLSL shader '%s'!\n", cString::To8Char(GetFullPath()).c_str());
				Log("Shader code:\n-------------------\n");
				LogShaderCode(mTranslation.msSource);
				Log("---------------------\n");
				Log("Compile log:\n%s\n", sError.c_str());
			}
			return false;
		}

		if(mModule) mpGfx->GetDevice()->DeferDelete(eVulkanDeferredType_ShaderModule, (unsigned long long)mModule);
		mModule = CreateModule(mpGfx->GetDevice()->GetDevice(), vSpirv);
		return mModule != VK_NULL_HANDLE;
	}

	//-----------------------------------------------------------------------

	void cVulkanShader::LogShaderCode(const tString& asCode)
	{
		tStringVec vLines;
		tString sSep = "\n";
		cString::GetStringVec(asCode, vLines, &sSep);
		for(size_t i=0; i<vLines.size(); ++i)
		{
			Log(" %04d: %s\n", (int)i+1, vLines[i].c_str());
		}
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PROGRAM
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static unsigned int glNextProgramId = 1;

	cVulkanProgram::cVulkanProgram(const tString& asName, cLowLevelGraphicsVulkan *apGfx) : iGpuProgram(asName, eGpuProgramFormat_GLSL)
	{
		mpGfx = apGfx;
		mlId = glNextProgramId++;
		mbLinked = false;
		mvModule[0] = mvModule[1] = VK_NULL_HANDLE;
		mvTranslation[0] = mvTranslation[1] = NULL;
		mRelinkedVertexModule = VK_NULL_HANDLE;
	}

	cVulkanProgram::~cVulkanProgram()
	{
		mpGfx->OnProgramDestroyed(this);
		mpGfx->GetDevice()->DeferDelete(eVulkanDeferredType_ShaderModule, (unsigned long long)mRelinkedVertexModule);
	}

	//-----------------------------------------------------------------------

	bool cVulkanProgram::Link()
	{
		cVulkanShader *pVtx = static_cast<cVulkanShader*>(mpShader[eGpuShaderType_Vertex]);
		cVulkanShader *pFrag = static_cast<cVulkanShader*>(mpShader[eGpuShaderType_Fragment]);
		if(pVtx==NULL || pVtx->GetModule()==VK_NULL_HANDLE)
		{
			Error("Failed to link GLSL program %s: no vertex shader\n",msName.c_str());
			return false;
		}

		mvModule[eGpuShaderType_Vertex] = pVtx->GetModule();
		mvTranslation[eGpuShaderType_Vertex] = &pVtx->GetTranslation();
		mvModule[eGpuShaderType_Fragment] = pFrag ? pFrag->GetModule() : VK_NULL_HANDLE;
		mvTranslation[eGpuShaderType_Fragment] = pFrag ? &pFrag->GetTranslation() : NULL;

		////////////////////////////////
		// Vulkan needs every varying the fragment shader reads to be written by the vertex shader
		if(pFrag)
		{
			const std::vector<cVulkanVaryingVar>& vInputs = pFrag->GetTranslation().mvVaryings;
			const std::vector<cVulkanVaryingVar>& vOutputs = pVtx->GetTranslation().mvVaryings;
			std::vector<cVulkanVaryingVar> vMissing;
			for(size_t i=0; i<vInputs.size(); ++i)
			{
				bool bFound = false;
				for(size_t j=0; j<vOutputs.size(); ++j) if(vOutputs[j].msName == vInputs[i].msName) bFound = true;
				if(bFound==false) vMissing.push_back(vInputs[i]);
			}

			if(vMissing.empty()==false)
			{
				tString sError;
				tSpirvVec vSpirv;
				if(	cVulkanShaderTranslator::Translate(pVtx->GetSource(), eGpuShaderType_Vertex, mpGfx->GetVaryingRegistry(),
														&vMissing, &mRelinkedVertexTranslation, &sError)==false ||
					mpGfx->GetShaderCompiler()->Compile(mRelinkedVertexTranslation.msSource, eGpuShaderType_Vertex, msName, vSpirv, &sError)==false)
				{
					Error("Failed to link GLSL program %s: %s\n",msName.c_str(), sError.c_str());
					return false;
				}

				VkShaderModuleCreateInfo createInfo = {};
				createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
				createInfo.codeSize = vSpirv.size()*4;
				createInfo.pCode = &vSpirv[0];
				if(mRelinkedVertexModule) mpGfx->GetDevice()->DeferDelete(eVulkanDeferredType_ShaderModule, (unsigned long long)mRelinkedVertexModule);
				mRelinkedVertexModule = VK_NULL_HANDLE;
				vkCreateShaderModule(mpGfx->GetDevice()->GetDevice(), &createInfo, NULL, &mRelinkedVertexModule);

				mvModule[eGpuShaderType_Vertex] = mRelinkedVertexModule;
				mvTranslation[eGpuShaderType_Vertex] = &mRelinkedVertexTranslation;
			}
		}

		////////////////////////////////
		// Uniform data with initial values, and samplers on unit 0
		for(int stage=0; stage<2; ++stage)
		{
			const cVulkanShaderTranslation *pTrans = mvTranslation[stage];
			mvUniformData[stage].clear();
			mvSamplerUnits[stage].clear();
			if(pTrans==NULL) continue;

			mvUniformData[stage].assign(pTrans->mlUniformBlockSize, 0);
			for(size_t i=0; i<pTrans->mvUniforms.size(); ++i)
			{
				const cVulkanUniformVar& var = pTrans->mvUniforms[i];
				if(var.mbHasInit) WriteUniform((eGpuShaderType)stage, (int)i, var.mvInit, 16, false);
			}
			mvSamplerUnits[stage].assign(pTrans->mvSamplers.size(), 0);
		}

		//Units from the fragment shader, set up before linking (as in OpenGL)
		if(pFrag)
		{
			for(int i=0; i<pFrag->GetSamplerUnitNum(); ++i)
			{
				const tString &sSamplerName = pFrag->GetSamplerUnit(i)->msName;
				int lUnit = pFrag->GetSamplerUnit(i)->mlUnit;

				bool bFound = false;
				const std::vector<cVulkanSamplerVar>& vSamplers = mvTranslation[eGpuShaderType_Fragment]->mvSamplers;
				for(size_t j=0; j<vSamplers.size(); ++j)
				{
					if(vSamplers[j].msName == sSamplerName)
					{
						mvSamplerUnits[eGpuShaderType_Fragment][j] = lUnit;
						bFound = true;
					}
				}
				if(bFound==false)
				{
					Error("Sampler %s does not exist, could not bind it to unit %d\n",sSamplerName.c_str(),lUnit);
				}
			}
		}

		mvVars.clear();
		mvVarValid.clear();
		mbLinked = true;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanProgram::Bind()
	{
		mpGfx->SetCurrentProgram(this);
	}

	void cVulkanProgram::UnBind()
	{
		mpGfx->SetCurrentProgram(NULL);
	}

	//-----------------------------------------------------------------------

	unsigned int cVulkanProgram::GetAttributeMask()
	{
		const cVulkanShaderTranslation *pTrans = mvTranslation[eGpuShaderType_Vertex];
		return pTrans ? pTrans->mlAttributeMask : 0;
	}

	//-----------------------------------------------------------------------

	bool cVulkanProgram::FindVar(const tString& asName, cVulkanProgramVar *apVar)
	{
		//"name[0]" is the same as "name"
		tString sName = asName;
		size_t lBracket = sName.find('[');
		if(lBracket != tString::npos && sName.substr(lBracket)=="[0]") sName = sName.substr(0, lBracket);

		apVar->msName = asName;
		bool bFound = false;
		for(int stage=0; stage<2; ++stage)
		{
			apVar->mlSampler[stage] = -1;
			apVar->mlUniform[stage] = -1;
			const cVulkanShaderTranslation *pTrans = mvTranslation[stage];
			if(pTrans==NULL) continue;

			for(size_t i=0; i<pTrans->mvUniforms.size(); ++i)
			{
				if(pTrans->mvUniforms[i].msName == sName){ apVar->mlUniform[stage] = (int)i; bFound = true;}
			}
			for(size_t i=0; i<pTrans->mvSamplers.size(); ++i)
			{
				if(pTrans->mvSamplers[i].msName == sName){ apVar->mlSampler[stage] = (int)i; bFound = true;}
			}
		}
		return bFound;
	}

	//-----------------------------------------------------------------------

	bool cVulkanProgram::SetSamplerToUnit(const tString& asSamplerName, int alUnit)
	{
		cVulkanProgramVar var;
		if(FindVar(asSamplerName, &var)==false) return false;

		bool bSet = false;
		for(int stage=0; stage<2; ++stage)
		{
			if(var.mlSampler[stage] >= 0)
			{
				mvSamplerUnits[stage][var.mlSampler[stage]] = alUnit;
				bSet = true;
			}
		}
		if(bSet==false) return false;

		//OpenGL binds the program for this and unbinds it after
		UnBind();
		return true;
	}

	//-----------------------------------------------------------------------

	int cVulkanProgram::GetVariableId(const tString& asName)
	{
		for(size_t i=0; i<mvVars.size(); ++i)
		{
			if(mvVarValid[i] && mvVars[i].msName == asName) return (int)i;
		}

		cVulkanProgramVar var;
		if(FindVar(asName, &var)==false) return -1;

		mvVars.push_back(var);
		mvVarValid.push_back(true);
		return (int)mvVars.size()-1;
	}

	//-----------------------------------------------------------------------

	bool cVulkanProgram::GetVariableAsId(const tString& asName, int alId)
	{
		if(alId<0) return false;

		//Already added?
		for(size_t i=0; i<mvVars.size(); ++i)
		{
			if(mvVarValid[i] && mvVars[i].msName == asName) return (int)i == alId;
		}

		cVulkanProgramVar var;
		if(FindVar(asName, &var)==false) return false;

		//Id taken by another variable?
		if(alId < (int)mvVars.size())
		{
			if(mvVarValid[alId]) return false;
		}
		else
		{
			mvVars.resize(alId+1);
			mvVarValid.resize(alId+1, false);
		}

		mvVars[alId] = var;
		mvVarValid[alId] = true;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanProgram::WriteUniform(eGpuShaderType aStage, int alUniform, const float *apValues, int alCount, bool abInt)
	{
		const cVulkanUniformVar& var = mvTranslation[aStage]->mvUniforms[alUniform];
		unsigned char *pData = &mvUniformData[aStage][var.mlOffset];

		int lComponents = 1;
		int lRows = 1;
		bool bIntType = false;
		switch(var.mType)
		{
		case eVulkanVarType_Float: lComponents = 1; break;
		case eVulkanVarType_Vec2: lComponents = 2; break;
		case eVulkanVarType_Vec3: lComponents = 3; break;
		case eVulkanVarType_Vec4: lComponents = 4; break;
		case eVulkanVarType_Int: case eVulkanVarType_Bool: lComponents = 1; bIntType = true; break;
		case eVulkanVarType_IVec2: case eVulkanVarType_BVec2: lComponents = 2; bIntType = true; break;
		case eVulkanVarType_IVec3: case eVulkanVarType_BVec3: lComponents = 3; bIntType = true; break;
		case eVulkanVarType_IVec4: case eVulkanVarType_BVec4: lComponents = 4; bIntType = true; break;
		case eVulkanVarType_Mat2: lComponents = 2; lRows = 2; break;
		case eVulkanVarType_Mat3: lComponents = 3; lRows = 3; break;
		case eVulkanVarType_Mat4: lComponents = 4; lRows = 4; break;
		}

		if(lRows > 1)
		{
			//Values are a row major 4x4 matrix (or fewer values for vectors), rows are padded to vec4
			for(int row=0; row<lRows; ++row)
			{
				float *pRow = (float*)(pData + row*16);
				for(int col=0; col<lComponents; ++col)
				{
					int lSrc = alCount >= 16 ? row*4 + col : row*lComponents + col;
					if(lSrc < alCount) pRow[col] = apValues[lSrc];
				}
			}
			return;
		}

		for(int i=0; i<lComponents && i<alCount; ++i)
		{
			if(bIntType)
			{
				int lVal = (int)apValues[i];
				memcpy(pData + i*4, &lVal, 4);
			}
			else
			{
				memcpy(pData + i*4, &apValues[i], 4);
			}
		}
	}

	//-----------------------------------------------------------------------

	bool cVulkanProgram::SetValues(int alVarId, const float *apValues, int alCount, bool abInt)
	{
		if(alVarId<0 || alVarId >= (int)mvVars.size() || mvVarValid[alVarId]==false) return false;

		//OpenGL makes the program current when setting a variable
		if(mpGfx->GetCurrentProgram() != this) Bind();

		const cVulkanProgramVar& var = mvVars[alVarId];
		for(int stage=0; stage<2; ++stage)
		{
			if(var.mlUniform[stage] >= 0)
			{
				WriteUniform((eGpuShaderType)stage, var.mlUniform[stage], apValues, alCount, abInt);
			}
			//An int set on a sampler is the texture unit
			else if(var.mlSampler[stage] >= 0 && abInt)
			{
				mvSamplerUnits[stage][var.mlSampler[stage]] = (int)apValues[0];
			}
		}
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanProgram::SetInt(int alVarId, int alX)
	{
		float fX = (float)alX;
		return SetValues(alVarId, &fX, 1, true);
	}

	bool cVulkanProgram::SetFloat(int alVarId, float afX)
	{
		return SetValues(alVarId, &afX, 1, false);
	}

	bool cVulkanProgram::SetVec2f(int alVarId, float afX,float afY)
	{
		float vX[2] = { afX, afY };
		return SetValues(alVarId, vX, 2, false);
	}

	bool cVulkanProgram::SetVec3f(int alVarId, float afX,float afY,float afZ)
	{
		float vX[3] = { afX, afY, afZ };
		return SetValues(alVarId, vX, 3, false);
	}

	bool cVulkanProgram::SetVec4f(int alVarId, float afX,float afY,float afZ, float afW)
	{
		float vX[4] = { afX, afY, afZ, afW };
		return SetValues(alVarId, vX, 4, false);
	}

	bool cVulkanProgram::SetMatrixf(int alVarId, const cMatrixf& aMtx)
	{
		//cMatrixf is row major and the uniform block too, so the values go in as they are
		return SetValues(alVarId, aMtx.v, 16, false);
	}

	bool cVulkanProgram::SetMatrixf(int alVarId, eGpuShaderMatrix aType, eGpuShaderMatrixOp aOp)
	{
		//Not needed for GLSL
		return false;
	}

	//-----------------------------------------------------------------------

}
