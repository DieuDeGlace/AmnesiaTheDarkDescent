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

#ifndef HPL_VULKAN_SHADER_TRANSLATOR_H
#define HPL_VULKAN_SHADER_TRANSLATOR_H

#include "system/SystemTypes.h"
#include "graphics/GraphicsTypes.h"

#include <map>
#include <vector>

namespace hpl {

	//-----------------------------------------

	//Descriptor bindings used by all translated shaders (set 0, pushed per draw)
	#define kVulkanBinding_VertexUniforms	0
	#define kVulkanBinding_FragmentUniforms	1

	//Sampler N (in declaration order) of a stage uses this binding + N. The texture is taken from the
	//unit the sampler is set to, when drawing, so units can change at any time like in OpenGL.
	#define kVulkanBinding_FragmentSamplers	100
	#define kVulkanBinding_VertexSamplers	116
	#define kVulkanMaxFragmentSamplers		16
	#define kVulkanMaxVertexSamplers		4

	//Vertex attribute locations, these replace gl_Vertex, gl_Normal etc.
	#define kVulkanAttrib_Position	0
	#define kVulkanAttrib_Normal	1
	#define kVulkanAttrib_Color0	2
	#define kVulkanAttrib_Color1	3
	#define kVulkanAttrib_Texture0	4	//gl_MultiTexCoord0-4 use 4-8
	#define kVulkanAttrib_Count		9

	//Fragment outputs, same as the max number of draw buffers
	#define kVulkanMaxFragmentOutputs kMaxDrawColorBuffers

	//-----------------------------------------

	enum eVulkanVarType
	{
		eVulkanVarType_Float,
		eVulkanVarType_Vec2,
		eVulkanVarType_Vec3,
		eVulkanVarType_Vec4,
		eVulkanVarType_Int,
		eVulkanVarType_IVec2,
		eVulkanVarType_IVec3,
		eVulkanVarType_IVec4,
		eVulkanVarType_Bool,
		eVulkanVarType_BVec2,
		eVulkanVarType_BVec3,
		eVulkanVarType_BVec4,
		eVulkanVarType_Mat2,
		eVulkanVarType_Mat3,
		eVulkanVarType_Mat4,
		eVulkanVarType_LastEnum
	};

	enum eVulkanSamplerType
	{
		eVulkanSamplerType_1D,
		eVulkanSamplerType_2D,
		eVulkanSamplerType_Rect,
		eVulkanSamplerType_Cube,
		eVulkanSamplerType_3D,
		eVulkanSamplerType_1DShadow,
		eVulkanSamplerType_2DShadow,
		eVulkanSamplerType_LastEnum
	};

	//Values the backend fills in from its own state (the old gl_ uniforms and fixed function state)
	enum eVulkanBuiltin
	{
		eVulkanBuiltin_ModelViewMatrix,
		eVulkanBuiltin_ProjectionMatrix,
		eVulkanBuiltin_ModelViewProjectionMatrix,
		eVulkanBuiltin_NormalMatrix,		//mat3, stored as 3 vec4 rows
		eVulkanBuiltin_TextureMatrix,
		eVulkanBuiltin_ClipPlanes,			//vec4[4] eye space planes
		eVulkanBuiltin_ClipEnable,			//vec4, 1 = plane active
		eVulkanBuiltin_AlphaTest,			//vec4(enabled, func, ref, 0)
		eVulkanBuiltin_LastEnum
	};

	//-----------------------------------------

	class cVulkanUniformVar
	{
	public:
		tString msName;
		eVulkanVarType mType;
		int mlArraySize;		//0 = not an array
		int mlOffset;			//Byte offset in the uniform block (std140, row major matrices)
		int mlArrayStride;
		bool mbHasInit;
		float mvInit[16];		//Initial value from the declaration ("uniform float x = 1.0;")
	};

	class cVulkanSamplerVar
	{
	public:
		tString msName;
		eVulkanSamplerType mType;
		int mlTempBinding;
	};

	class cVulkanVaryingVar
	{
	public:
		tString msName;
		tString msDecl;			//Type and array part, eg "vec4" or "vec3[2]"
		int mlLocation;
	};

	//-----------------------------------------

	/**
	 * Gives every varying name its own location, so vertex and fragment shaders that are translated
	 * separately still match up. One registry is shared by all shaders.
	 */
	class cVulkanVaryingRegistry
	{
	public:
		cVulkanVaryingRegistry() : mlNextLocation(0) {}

		int GetLocation(const tString& asName, int alSlots);
		int GetUsedLocations(){ return mlNextLocation;}

	private:
		std::map<tString, int> m_mapLocations;
		int mlNextLocation;
	};

	//-----------------------------------------

	class cVulkanShaderTranslation
	{
	public:
		cVulkanShaderTranslation();

		int GetBuiltinOffset(eVulkanBuiltin aBuiltin) const { return mvBuiltinOffset[aBuiltin];}
		const cVulkanUniformVar* GetUniform(const tString& asName) const;

		tString msSource;		//GLSL 450 for Vulkan
		eGpuShaderType mType;

		std::vector<cVulkanUniformVar> mvUniforms;
		int mvBuiltinOffset[eVulkanBuiltin_LastEnum];	//-1 if not used
		int mlUniformBlockSize;		//0 = no uniform block

		std::vector<cVulkanSamplerVar> mvSamplers;

		std::vector<cVulkanVaryingVar> mvVaryings;	//Outputs in vertex shaders, inputs in fragment shaders

		unsigned int mlAttributeMask;	//Bit N = attribute location N is read (vertex only)
	};

	//-----------------------------------------

	/**
	 * Translates the GLSL 1.20 shaders the game ships with (after the HPL preprocessor) into GLSL 4.50 for Vulkan.
	 * Built-in gl_ variables become attributes, varyings and uniform block members, loose uniforms are gathered
	 * into one uniform block per stage, and a wrapper main adds the OpenGL depth range, clip planes and alpha test.
	 */
	class cVulkanShaderTranslator
	{
	public:
		/**
		 * \param apExtraOutputs varyings a vertex shader must also output (the fragment shader reads them but this
		 *		  vertex shader does not write them, which Vulkan does not allow). May be NULL.
		 */
		static bool Translate(	const tString& asSource, eGpuShaderType aType, cVulkanVaryingRegistry *apRegistry,
								const std::vector<cVulkanVaryingVar> *apExtraOutputs,
								cVulkanShaderTranslation *apOut, tString *apError);

		static int GetVarTypeSize(eVulkanVarType aType);
		static bool GetVarTypeFromString(const tString& asType, eVulkanVarType *apType);
		static bool GetSamplerTypeFromString(const tString& asType, eVulkanSamplerType *apType);
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_SHADER_TRANSLATOR_H
