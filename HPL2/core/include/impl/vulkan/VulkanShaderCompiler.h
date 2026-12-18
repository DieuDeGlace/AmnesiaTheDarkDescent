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

#ifndef HPL_VULKAN_SHADER_COMPILER_H
#define HPL_VULKAN_SHADER_COMPILER_H

#include "system/SystemTypes.h"
#include "graphics/GraphicsTypes.h"

#include <vector>

namespace hpl {

	//-----------------------------------------

	typedef std::vector<unsigned int> tSpirvVec;

	//-----------------------------------------

	/**
	 * Compiles Vulkan GLSL to SPIR-V with shaderc. Results are cached on disk, keyed by the source,
	 * so shaders only compile the first time the game sees them.
	 */
	class cVulkanShaderCompiler
	{
	public:
		cVulkanShaderCompiler();
		~cVulkanShaderCompiler();

		/**
		 * \param asCacheDir folder for compiled shaders, empty for no cache.
		 */
		void SetCacheDir(const tWString& asCacheDir);

		bool Compile(const tString& asSource, eGpuShaderType aType, const tString& asName,
					 tSpirvVec& avSpirv, tString *apError);

		/**
		 * Compiles a GLSL 450 compute shader (engine-owned, not translated from GLSL 1.20).
		 */
		bool CompileCompute(const tString& asSource, const tString& asName,
							tSpirvVec& avSpirv, tString *apError);

		/**
		 * Changes the descriptor binding of variables compiled with binding alFrom to alTo.
		 */
		static void PatchBinding(tSpirvVec& avSpirv, unsigned int alFrom, unsigned int alTo);

		int GetCompileCount(){ return mlCompileCount;}
		int GetCacheHitCount(){ return mlCacheHitCount;}

	private:
		bool CompileShader(const tString& asSource, int alKind, const tString& asCacheTag,
							const tString& asName, tSpirvVec& avSpirv, tString *apError);

		void *mpCompiler;
		tWString msCacheDir;
		int mlCompileCount;
		int mlCacheHitCount;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_SHADER_COMPILER_H
