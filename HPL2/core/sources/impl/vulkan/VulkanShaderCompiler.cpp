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

#include "impl/vulkan/VulkanShaderCompiler.h"

#include "system/LowLevelSystem.h"
#include "system/String.h"
#include "system/Platform.h"

#include <shaderc/shaderc.h>
#include <cstdio>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// HELPERS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	//64 bit FNV-1a, used as the cache file name
	static unsigned long long HashString(const tString& asX, unsigned long long alHash)
	{
		for(size_t i=0; i<asX.size(); ++i)
		{
			alHash ^= (unsigned char)asX[i];
			alHash *= 1099511628211ULL;
		}
		return alHash;
	}

	//Bump this when the translation or compile options change, so old cache files are not used
	#define kVulkanShaderCacheVersion "1"

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanShaderCompiler::cVulkanShaderCompiler()
	{
		mpCompiler = shaderc_compiler_initialize();
		mlCompileCount = 0;
		mlCacheHitCount = 0;
	}

	cVulkanShaderCompiler::~cVulkanShaderCompiler()
	{
		if(mpCompiler) shaderc_compiler_release((shaderc_compiler_t)mpCompiler);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cVulkanShaderCompiler::SetCacheDir(const tWString& asCacheDir)
	{
		msCacheDir = asCacheDir;
		if(msCacheDir != _W("") && cPlatform::FolderExists(msCacheDir)==false)
		{
			cPlatform::CreateFolder(msCacheDir);
		}
	}

	//-----------------------------------------------------------------------

	bool cVulkanShaderCompiler::Compile(const tString& asSource, eGpuShaderType aType, const tString& asName,
										tSpirvVec& avSpirv, tString *apError)
	{
		if(aType == eGpuShaderType_Vertex)
			return CompileShader(asSource, shaderc_vertex_shader, "v" kVulkanShaderCacheVersion, asName, avSpirv, apError);
		return CompileShader(asSource, shaderc_fragment_shader, "f" kVulkanShaderCacheVersion, asName, avSpirv, apError);
	}

	//-----------------------------------------------------------------------

	bool cVulkanShaderCompiler::CompileCompute(const tString& asSource, const tString& asName,
												tSpirvVec& avSpirv, tString *apError)
	{
		return CompileShader(asSource, shaderc_compute_shader, "c" kVulkanShaderCacheVersion, asName, avSpirv, apError);
	}

	//-----------------------------------------------------------------------

	bool cVulkanShaderCompiler::CompileShader(const tString& asSource, int alKind, const tString& asCacheTag,
											const tString& asName, tSpirvVec& avSpirv, tString *apError)
	{
		shaderc_shader_kind kind = (shaderc_shader_kind)alKind;

		////////////////////////////
		// Cache
		tWString sCacheFile;
		if(msCacheDir != _W(""))
		{
			unsigned long long lHash = HashString(asSource, 14695981039346656037ULL);
			lHash = HashString(asCacheTag, lHash);

			char sHash[32];
			sprintf(sHash, "%016llx.spv", lHash);
			sCacheFile = msCacheDir + _W("/") + cString::To16Char(sHash);

			if(cPlatform::FileExists(sCacheFile))
			{
				unsigned int lSize = cPlatform::GetFileSize(sCacheFile);
				if(lSize >= 20 && lSize % 4 == 0)
				{
					avSpirv.resize(lSize/4);
					cPlatform::CopyFileToBuffer(sCacheFile, &avSpirv[0], lSize);
					if(avSpirv[0] == 0x07230203)
					{
						++mlCacheHitCount;
						return true;
					}
				}
			}
		}

		////////////////////////////
		// Compile
		if(mpCompiler==NULL)
		{
			if(apError) *apError = "Shader compiler could not be initialized";
			return false;
		}

		shaderc_compile_options_t options = shaderc_compile_options_initialize();
		shaderc_compile_options_set_target_env(options, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_3);
		shaderc_compile_options_set_optimization_level(options, shaderc_optimization_level_performance);

		shaderc_compilation_result_t result = shaderc_compile_into_spv(	(shaderc_compiler_t)mpCompiler,
																		asSource.c_str(), asSource.size(), kind,
																		asName.c_str(), "main", options);
		shaderc_compile_options_release(options);

		bool bOk = shaderc_result_get_compilation_status(result) == shaderc_compilation_status_success;
		if(bOk)
		{
			size_t lBytes = shaderc_result_get_length(result);
			avSpirv.resize(lBytes/4);
			memcpy(&avSpirv[0], shaderc_result_get_bytes(result), lBytes);
		}
		else if(apError)
		{
			*apError = shaderc_result_get_error_message(result);
		}
		shaderc_result_release(result);

		if(bOk==false) return false;
		++mlCompileCount;

		////////////////////////////
		// Save to cache
		if(sCacheFile != _W(""))
		{
			FILE *pFile = cPlatform::OpenFile(sCacheFile, _W("wb"));
			if(pFile)
			{
				fwrite(&avSpirv[0], 4, avSpirv.size(), pFile);
				fclose(pFile);
			}
		}

		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanShaderCompiler::PatchBinding(tSpirvVec& avSpirv, unsigned int alFrom, unsigned int alTo)
	{
		const unsigned int lOpDecorate = 71;
		const unsigned int lDecorationBinding = 33;

		//Skip the 5 word header, then walk the instructions
		size_t lPos = 5;
		while(lPos < avSpirv.size())
		{
			unsigned int lWord = avSpirv[lPos];
			unsigned int lCount = lWord >> 16;
			unsigned int lOpCode = lWord & 0xFFFF;
			if(lCount == 0) break;

			if(lOpCode == lOpDecorate && lCount >= 4 && avSpirv[lPos+2] == lDecorationBinding && avSpirv[lPos+3] == alFrom)
			{
				avSpirv[lPos+3] = alTo;
			}

			lPos += lCount;
		}
	}

	//-----------------------------------------------------------------------

}
