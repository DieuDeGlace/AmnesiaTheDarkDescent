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

#include "impl/vulkan/VulkanShaderTranslator.h"

#include "system/String.h"

#include <cstring>
#include <cstdlib>
#include <cctype>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// HELPERS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static bool IsIdentStart(char c){ return isalpha((unsigned char)c) || c=='_';}
	static bool IsIdentChar(char c){ return isalnum((unsigned char)c) || c=='_';}

	static tString Trim(const tString& asX)
	{
		size_t lStart = asX.find_first_not_of(" \t\r\n");
		if(lStart == tString::npos) return "";
		size_t lEnd = asX.find_last_not_of(" \t\r\n");
		return asX.substr(lStart, lEnd-lStart+1);
	}

	//Number of new lines in a string, used to keep line numbers in error messages right
	static tString NewLinesOf(const tString& asX)
	{
		tString sRet;
		for(size_t i=0; i<asX.size(); ++i) if(asX[i]=='\n') sRet += '\n';
		return sRet;
	}

	//-----------------------------------------------------------------------

	/**
	 * Removes // and block comments, keeping new lines.
	 */
	static tString StripComments(const tString& asSource)
	{
		tString sOut;
		sOut.reserve(asSource.size());

		size_t i=0;
		while(i < asSource.size())
		{
			char c = asSource[i];
			char cNext = i+1 < asSource.size() ? asSource[i+1] : 0;

			if(c=='/' && cNext=='/')
			{
				while(i < asSource.size() && asSource[i]!='\n') ++i;
			}
			else if(c=='/' && cNext=='*')
			{
				i += 2;
				while(i+1 < asSource.size() && !(asSource[i]=='*' && asSource[i+1]=='/'))
				{
					if(asSource[i]=='\n') sOut += '\n';
					++i;
				}
				i += 2;
				sOut += ' ';
			}
			else
			{
				sOut += c;
				++i;
			}
		}

		return sOut;
	}

	//-----------------------------------------------------------------------

	/**
	 * Splits the source into top level statements: declarations ending with ';', function definitions
	 * ending with '}' and preprocessor lines.
	 */
	static void SplitTopLevel(const tString& asSource, tStringVec& avStatements)
	{
		int lDepth=0;
		size_t lStart=0;
		bool bLineStart = true;

		for(size_t i=0; i<asSource.size(); ++i)
		{
			char c = asSource[i];

			//Preprocessor line
			if(c=='#' && bLineStart && lDepth==0)
			{
				if(i > lStart) avStatements.push_back(asSource.substr(lStart, i-lStart));
				size_t lEnd = asSource.find('\n', i);
				if(lEnd == tString::npos) lEnd = asSource.size();
				avStatements.push_back(asSource.substr(i, lEnd-i));
				i = lEnd-1;
				lStart = lEnd;
				continue;
			}

			if(c=='\n')										bLineStart = true;
			else if(c!=' ' && c!='\t' && c!='\r')			bLineStart = false;

			if(c=='{') ++lDepth;
			else if(c=='}')
			{
				--lDepth;
				if(lDepth==0)
				{
					avStatements.push_back(asSource.substr(lStart, i-lStart+1));
					lStart = i+1;
				}
			}
			else if(c==';' && lDepth==0)
			{
				avStatements.push_back(asSource.substr(lStart, i-lStart+1));
				lStart = i+1;
			}
		}

		if(lStart < asSource.size()) avStatements.push_back(asSource.substr(lStart));
	}

	//-----------------------------------------------------------------------

	/**
	 * Splits a string into words (identifiers, numbers and single symbols).
	 */
	static void Tokenize(const tString& asX, tStringVec& avTokens)
	{
		size_t i=0;
		while(i < asX.size())
		{
			char c = asX[i];
			if(isspace((unsigned char)c)){ ++i; continue;}

			if(IsIdentChar(c) || c=='.')
			{
				size_t lStart = i;
				while(i < asX.size() && (IsIdentChar(asX[i]) || asX[i]=='.')) ++i;
				avTokens.push_back(asX.substr(lStart, i-lStart));
			}
			else
			{
				avTokens.push_back(tString(1,c));
				++i;
			}
		}
	}

	//-----------------------------------------------------------------------

	static int RoundUp(int alX, int alAlign){ return (alX + alAlign-1) / alAlign * alAlign;}

	static void GetStd140SizeAndAlign(eVulkanVarType aType, int *apSize, int *apAlign)
	{
		switch(aType)
		{
		case eVulkanVarType_Float: case eVulkanVarType_Int: case eVulkanVarType_Bool:
			*apSize = 4; *apAlign = 4; break;
		case eVulkanVarType_Vec2: case eVulkanVarType_IVec2: case eVulkanVarType_BVec2:
			*apSize = 8; *apAlign = 8; break;
		case eVulkanVarType_Vec3: case eVulkanVarType_IVec3: case eVulkanVarType_BVec3:
			*apSize = 12; *apAlign = 16; break;
		case eVulkanVarType_Vec4: case eVulkanVarType_IVec4: case eVulkanVarType_BVec4:
			*apSize = 16; *apAlign = 16; break;
		//Row major: one padded vec4 per row
		case eVulkanVarType_Mat2: *apSize = 32; *apAlign = 16; break;
		case eVulkanVarType_Mat3: *apSize = 48; *apAlign = 16; break;
		case eVulkanVarType_Mat4: *apSize = 64; *apAlign = 16; break;
		default: *apSize = 16; *apAlign = 16; break;
		}
	}

	static int GetVaryingSlots(const tString& asType)
	{
		if(asType=="mat2") return 2;
		if(asType=="mat3") return 3;
		if(asType=="mat4") return 4;
		return 1;
	}

	//-----------------------------------------------------------------------

	static const char* gvBuiltinNames[eVulkanBuiltin_LastEnum] =
	{
		"hpl_ModelViewMatrix",
		"hpl_ProjectionMatrix",
		"hpl_ModelViewProjectionMatrix",
		"hpl_NormalMatrix",
		"hpl_TextureMatrix",
		"hpl_ClipPlanes",
		"hpl_ClipEnable",
		"hpl_AlphaTest",
	};

	static const char* gvBuiltinDecls[eVulkanBuiltin_LastEnum] =
	{
		"mat4 hpl_ModelViewMatrix",
		"mat4 hpl_ProjectionMatrix",
		"mat4 hpl_ModelViewProjectionMatrix",
		"mat3 hpl_NormalMatrix",
		"mat4 hpl_TextureMatrix",
		"vec4 hpl_ClipPlanes[4]",
		"vec4 hpl_ClipEnable",
		"vec4 hpl_AlphaTest",
	};

	static const int gvBuiltinSizes[eVulkanBuiltin_LastEnum] = { 64, 64, 64, 48, 64, 64, 16, 16 };

	//-----------------------------------------------------------------------

	//State gathered while translating one shader
	class cTranslateContext
	{
	public:
		eGpuShaderType mType;
		bool mvBuiltinUsed[eVulkanBuiltin_LastEnum];
		unsigned int mlAttributeMask;
		std::vector<tString> mvBuiltinVaryings;	//hplVar_ names
		bool mbUsesFragColor;
		bool mbUsesFragData;
		bool mbUsesClipVertex;
		tString msError;
	};

	static void AddBuiltinVarying(cTranslateContext& aCtx, const tString& asName)
	{
		for(size_t i=0; i<aCtx.mvBuiltinVaryings.size(); ++i) if(aCtx.mvBuiltinVaryings[i]==asName) return;
		aCtx.mvBuiltinVaryings.push_back(asName);
	}

	//-----------------------------------------------------------------------

	/**
	 * Reads "[N]" after an identifier, returns -1 if there is no literal index.
	 */
	static int ReadLiteralIndex(const tString& asX, size_t& alPos)
	{
		size_t i = alPos;
		while(i < asX.size() && isspace((unsigned char)asX[i])) ++i;
		if(i >= asX.size() || asX[i] != '[') return -1;
		++i;
		while(i < asX.size() && isspace((unsigned char)asX[i])) ++i;
		size_t lNumStart = i;
		while(i < asX.size() && isdigit((unsigned char)asX[i])) ++i;
		if(i==lNumStart) return -1;
		int lIdx = atoi(asX.substr(lNumStart, i-lNumStart).c_str());
		while(i < asX.size() && isspace((unsigned char)asX[i])) ++i;
		if(i >= asX.size() || asX[i] != ']') return -1;
		alPos = i+1;
		return lIdx;
	}

	//-----------------------------------------------------------------------

	/**
	 * Replaces the old built-in names in code with the Vulkan ones and records what is used.
	 */
	static tString ReplaceBuiltins(const tString& asCode, cTranslateContext& aCtx)
	{
		bool bVertex = aCtx.mType == eGpuShaderType_Vertex;

		tString sOut;
		sOut.reserve(asCode.size() + 64);

		size_t i=0;
		while(i < asCode.size())
		{
			char c = asCode[i];

			////////////////////////////
			// Numbers, copy as is (so "1.0e5" is not read as an identifier)
			if(isdigit((unsigned char)c) || (c=='.' && i+1<asCode.size() && isdigit((unsigned char)asCode[i+1])))
			{
				size_t lStart = i;
				while(i < asCode.size())
				{
					char n = asCode[i];
					if(IsIdentChar(n) || n=='.') ++i;
					else if((n=='+' || n=='-') && (asCode[i-1]=='e' || asCode[i-1]=='E')) ++i;
					else break;
				}
				sOut += asCode.substr(lStart, i-lStart);
				continue;
			}

			if(IsIdentStart(c)==false)
			{
				sOut += c;
				++i;
				continue;
			}

			////////////////////////////
			// Identifier
			size_t lStart = i;
			while(i < asCode.size() && IsIdentChar(asCode[i])) ++i;
			tString sIdent = asCode.substr(lStart, i-lStart);

			if(sIdent=="main"){ sOut += "hplUserMain"; continue;}

			if(sIdent=="ftransform")
			{
				aCtx.mvBuiltinUsed[eVulkanBuiltin_ModelViewProjectionMatrix] = true;
				aCtx.mlAttributeMask |= 1 << kVulkanAttrib_Position;
				sOut += "hplFTransform";
				continue;
			}

			if(sIdent.size() < 3 || sIdent[0]!='g' || sIdent[1]!='l' || sIdent[2]!='_')
			{
				sOut += sIdent;
				continue;
			}

			////////////////////////////
			// Matrices
			if(sIdent=="gl_ModelViewMatrix")			{ aCtx.mvBuiltinUsed[eVulkanBuiltin_ModelViewMatrix]=true; sOut += "hpl_ModelViewMatrix";}
			else if(sIdent=="gl_ProjectionMatrix")		{ aCtx.mvBuiltinUsed[eVulkanBuiltin_ProjectionMatrix]=true; sOut += "hpl_ProjectionMatrix";}
			else if(sIdent=="gl_ModelViewProjectionMatrix"){ aCtx.mvBuiltinUsed[eVulkanBuiltin_ModelViewProjectionMatrix]=true; sOut += "hpl_ModelViewProjectionMatrix";}
			else if(sIdent=="gl_NormalMatrix")			{ aCtx.mvBuiltinUsed[eVulkanBuiltin_NormalMatrix]=true; sOut += "hpl_NormalMatrix";}
			else if(sIdent=="gl_ModelViewMatrixInverse")			{ aCtx.mvBuiltinUsed[eVulkanBuiltin_ModelViewMatrix]=true; sOut += "inverse(hpl_ModelViewMatrix)";}
			else if(sIdent=="gl_ModelViewMatrixTranspose")			{ aCtx.mvBuiltinUsed[eVulkanBuiltin_ModelViewMatrix]=true; sOut += "transpose(hpl_ModelViewMatrix)";}
			else if(sIdent=="gl_ModelViewMatrixInverseTranspose")	{ aCtx.mvBuiltinUsed[eVulkanBuiltin_ModelViewMatrix]=true; sOut += "transpose(inverse(hpl_ModelViewMatrix))";}
			else if(sIdent=="gl_ProjectionMatrixInverse")			{ aCtx.mvBuiltinUsed[eVulkanBuiltin_ProjectionMatrix]=true; sOut += "inverse(hpl_ProjectionMatrix)";}
			else if(sIdent=="gl_ModelViewProjectionMatrixInverse")	{ aCtx.mvBuiltinUsed[eVulkanBuiltin_ModelViewProjectionMatrix]=true; sOut += "inverse(hpl_ModelViewProjectionMatrix)";}
			else if(sIdent=="gl_TextureMatrix")
			{
				//Only one texture matrix is kept, the engine does not use them per unit
				if(ReadLiteralIndex(asCode, i) < 0){ aCtx.msError = "gl_TextureMatrix needs a constant index"; return "";}
				aCtx.mvBuiltinUsed[eVulkanBuiltin_TextureMatrix] = true;
				sOut += "hpl_TextureMatrix";
			}
			////////////////////////////
			// Varyings
			else if(sIdent=="gl_TexCoord")
			{
				int lIdx = ReadLiteralIndex(asCode, i);
				if(lIdx < 0 || lIdx >= kMaxTextureUnits){ aCtx.msError = "gl_TexCoord needs a constant index below 8"; return "";}
				tString sName = "hplVar_TexCoord" + cString::ToString(lIdx);
				AddBuiltinVarying(aCtx, sName);
				sOut += sName;
			}
			else if(bVertex && sIdent=="gl_FrontColor")				{ AddBuiltinVarying(aCtx, "hplVar_Color0"); sOut += "hplVar_Color0";}
			else if(bVertex && sIdent=="gl_FrontSecondaryColor")	{ AddBuiltinVarying(aCtx, "hplVar_Color1"); sOut += "hplVar_Color1";}
			else if(!bVertex && sIdent=="gl_Color")					{ AddBuiltinVarying(aCtx, "hplVar_Color0"); sOut += "hplVar_Color0";}
			else if(!bVertex && sIdent=="gl_SecondaryColor")		{ AddBuiltinVarying(aCtx, "hplVar_Color1"); sOut += "hplVar_Color1";}
			////////////////////////////
			// Vertex attributes
			else if(bVertex && sIdent=="gl_Vertex")			{ aCtx.mlAttributeMask |= 1<<kVulkanAttrib_Position; sOut += "hplIn_Position";}
			else if(bVertex && sIdent=="gl_Normal")			{ aCtx.mlAttributeMask |= 1<<kVulkanAttrib_Normal; sOut += "hplIn_Normal";}
			else if(bVertex && sIdent=="gl_Color")			{ aCtx.mlAttributeMask |= 1<<kVulkanAttrib_Color0; sOut += "hplIn_Color0";}
			else if(bVertex && sIdent=="gl_SecondaryColor")	{ aCtx.mlAttributeMask |= 1<<kVulkanAttrib_Color1; sOut += "hplIn_Color1";}
			else if(bVertex && sIdent.compare(0, 16, "gl_MultiTexCoord")==0 && sIdent.size()==17)
			{
				int lUnit = sIdent[16]-'0';
				if(lUnit < 0 || lUnit > 4){ aCtx.msError = "Only gl_MultiTexCoord0-4 are supported"; return "";}
				aCtx.mlAttributeMask |= 1<<(kVulkanAttrib_Texture0+lUnit);
				sOut += "hplIn_Texture" + cString::ToString(lUnit);
			}
			else if(bVertex && sIdent=="gl_ClipVertex")	{ aCtx.mbUsesClipVertex = true; sOut += "hplClipVertex";}
			////////////////////////////
			// Fragment output
			else if(!bVertex && sIdent=="gl_FragColor")	{ aCtx.mbUsesFragColor = true; sOut += "hplFragColor";}
			else if(!bVertex && sIdent=="gl_FragData")	{ aCtx.mbUsesFragData = true; sOut += "hplFragData";}
			////////////////////////////
			// Same in Vulkan GLSL (gl_Position, gl_FragCoord, ...)
			else
			{
				sOut += sIdent;
			}
		}

		return sOut;
	}

	//-----------------------------------------------------------------------

	/**
	 * Parses "uniform/varying/attribute [qualifiers] type name[N] = init, name2;"
	 * \return false if the statement is not a declaration of that kind.
	 */
	class cParsedDecl
	{
	public:
		tString msName;
		int mlArraySize;
		tString msInit;
	};

	static bool ParseDeclaration(const tString& asStatement, tString& asKeyword, tString& asType, std::vector<cParsedDecl>& avDecls)
	{
		tStringVec vTokens;
		Tokenize(asStatement, vTokens);
		if(vTokens.empty()) return false;

		size_t lPos=0;
		asKeyword = "";
		//Qualifiers before the keyword
		while(lPos < vTokens.size())
		{
			const tString& sT = vTokens[lPos];
			if(sT=="uniform" || sT=="varying" || sT=="attribute"){ asKeyword = sT; ++lPos; break;}
			if(sT=="invariant" || sT=="centroid" || sT=="flat" || sT=="smooth" || sT=="noperspective"){ ++lPos; continue;}
			return false;
		}
		if(asKeyword=="") return false;

		//Precision qualifiers
		while(lPos < vTokens.size() && (vTokens[lPos]=="lowp" || vTokens[lPos]=="mediump" || vTokens[lPos]=="highp")) ++lPos;
		if(lPos >= vTokens.size()) return false;

		asType = vTokens[lPos++];

		//Declarators
		while(lPos < vTokens.size())
		{
			cParsedDecl decl;
			decl.msName = vTokens[lPos++];
			decl.mlArraySize = 0;

			if(lPos < vTokens.size() && vTokens[lPos]=="[")
			{
				if(lPos+2 >= vTokens.size() || vTokens[lPos+2]!="]") return false;
				decl.mlArraySize = atoi(vTokens[lPos+1].c_str());
				if(decl.mlArraySize <= 0) return false;
				lPos += 3;
			}

			if(lPos < vTokens.size() && vTokens[lPos]=="=")
			{
				++lPos;
				int lDepth = 0;
				while(lPos < vTokens.size())
				{
					const tString& sT = vTokens[lPos];
					if(sT=="(") ++lDepth;
					else if(sT==")") --lDepth;
					else if(lDepth==0 && (sT=="," || sT==";")) break;
					decl.msInit += sT + " ";
					++lPos;
				}
			}

			avDecls.push_back(decl);

			if(lPos < vTokens.size() && vTokens[lPos]==",") { ++lPos; continue;}
			break;
		}

		return avDecls.empty()==false;
	}

	//-----------------------------------------------------------------------

	static void ParseInitValues(const tString& asInit, float *apValues, int alMax)
	{
		int lCount=0;
		const char *pStr = asInit.c_str();
		while(*pStr && lCount < alMax)
		{
			if(isdigit((unsigned char)*pStr) || *pStr=='.' || *pStr=='-' || *pStr=='+')
			{
				char *pEnd = NULL;
				double fVal = strtod(pStr, &pEnd);
				if(pEnd != pStr)
				{
					apValues[lCount++] = (float)fVal;
					pStr = pEnd;
					continue;
				}
			}
			else if(strncmp(pStr, "true", 4)==0){ apValues[lCount++] = 1; pStr += 4; continue;}
			++pStr;
		}
		//A single value initializing a vector or matrix ("vec3(1.0)") fills all
		if(lCount==1) for(int i=1; i<alMax; ++i) apValues[i] = apValues[0];
	}

	//-----------------------------------------------------------------------

	static const char* GetSamplerDecl(eVulkanSamplerType aType)
	{
		switch(aType)
		{
		case eVulkanSamplerType_1D:			return "sampler1D";
		case eVulkanSamplerType_2D:			return "sampler2D";
		case eVulkanSamplerType_Rect:		return "sampler2D";		//Read with an unnormalized sampler
		case eVulkanSamplerType_Cube:		return "samplerCube";
		case eVulkanSamplerType_3D:			return "sampler3D";
		case eVulkanSamplerType_1DShadow:	return "sampler1DShadow";
		case eVulkanSamplerType_2DShadow:	return "sampler2DShadow";
		}
		return "sampler2D";
	}

	//-----------------------------------------------------------------------

	static const char* gsPrelude =
		"#version 450\n"
		//Old texture functions
		"#define texture1D texture\n"
		"#define texture2D texture\n"
		"#define texture3D texture\n"
		"#define textureCube texture\n"
		"#define texture1DProj textureProj\n"
		"#define texture2DProj textureProj\n"
		"#define texture3DProj textureProj\n"
		"#define texture1DLod textureLod\n"
		"#define texture2DLod textureLod\n"
		"#define texture3DLod textureLod\n"
		"#define textureCubeLod textureLod\n"
		"#define texture2DRect(s,c) textureLod(s,c,0.0)\n"
		"#define texture2DRectProj(s,c) hplRectProj(s,c)\n"
		"#define shadow1D(s,c) vec4(texture(s,c))\n"
		"#define shadow2D(s,c) vec4(texture(s,c))\n"
		"#define shadow1DProj(s,c) vec4(textureProj(s,c))\n"
		"#define shadow2DProj(s,c) vec4(textureProj(s,c))\n";

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// VARYING REGISTRY
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	int cVulkanVaryingRegistry::GetLocation(const tString& asName, int alSlots)
	{
		std::map<tString, int>::iterator it = m_mapLocations.find(asName);
		if(it != m_mapLocations.end()) return it->second;

		int lLocation = mlNextLocation;
		mlNextLocation += alSlots;
		m_mapLocations.insert(std::map<tString, int>::value_type(asName, lLocation));
		return lLocation;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// TRANSLATION
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanShaderTranslation::cVulkanShaderTranslation()
	{
		mType = eGpuShaderType_Vertex;
		for(int i=0; i<eVulkanBuiltin_LastEnum; ++i) mvBuiltinOffset[i] = -1;
		mlUniformBlockSize = 0;
		mlAttributeMask = 0;
	}

	const cVulkanUniformVar* cVulkanShaderTranslation::GetUniform(const tString& asName) const
	{
		for(size_t i=0; i<mvUniforms.size(); ++i)
		{
			if(mvUniforms[i].msName == asName) return &mvUniforms[i];
		}
		return NULL;
	}

	//-----------------------------------------------------------------------

	int cVulkanShaderTranslator::GetVarTypeSize(eVulkanVarType aType)
	{
		int lSize, lAlign;
		GetStd140SizeAndAlign(aType, &lSize, &lAlign);
		return lSize;
	}

	bool cVulkanShaderTranslator::GetVarTypeFromString(const tString& asType, eVulkanVarType *apType)
	{
		static const char* vNames[eVulkanVarType_LastEnum] = {
			"float","vec2","vec3","vec4","int","ivec2","ivec3","ivec4","bool","bvec2","bvec3","bvec4","mat2","mat3","mat4"};
		for(int i=0; i<eVulkanVarType_LastEnum; ++i)
		{
			if(asType == vNames[i]){ *apType = (eVulkanVarType)i; return true;}
		}
		return false;
	}

	bool cVulkanShaderTranslator::GetSamplerTypeFromString(const tString& asType, eVulkanSamplerType *apType)
	{
		if(asType=="sampler1D")				*apType = eVulkanSamplerType_1D;
		else if(asType=="sampler2D")		*apType = eVulkanSamplerType_2D;
		else if(asType=="sampler2DRect")	*apType = eVulkanSamplerType_Rect;
		else if(asType=="samplerCube")		*apType = eVulkanSamplerType_Cube;
		else if(asType=="sampler3D")		*apType = eVulkanSamplerType_3D;
		else if(asType=="sampler1DShadow")	*apType = eVulkanSamplerType_1DShadow;
		else if(asType=="sampler2DShadow")	*apType = eVulkanSamplerType_2DShadow;
		else return false;
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanShaderTranslator::Translate(const tString& asSource, eGpuShaderType aType, cVulkanVaryingRegistry *apRegistry,
											const std::vector<cVulkanVaryingVar> *apExtraOutputs,
											cVulkanShaderTranslation *apOut, tString *apError)
	{
		bool bVertex = aType == eGpuShaderType_Vertex;

		cTranslateContext ctx;
		ctx.mType = aType;
		for(int i=0; i<eVulkanBuiltin_LastEnum; ++i) ctx.mvBuiltinUsed[i] = false;
		ctx.mlAttributeMask = 0;
		ctx.mbUsesFragColor = false;
		ctx.mbUsesFragData = false;
		ctx.mbUsesClipVertex = false;

		*apOut = cVulkanShaderTranslation();
		apOut->mType = aType;

		tStringVec vStatements;
		SplitTopLevel(StripComments(asSource), vStatements);

		////////////////////////////////
		// Go through the top level statements, pull out declarations
		tString sBody;
		std::vector<tString> vUserVaryingDecls;
		std::vector<cParsedDecl> vUniformDecls;
		std::vector<eVulkanVarType> vUniformTypes;
		tString sSamplerDecls;
		int lAttribLocation = kVulkanAttrib_Count;
		tString sAttribDecls;

		for(size_t lStatement=0; lStatement<vStatements.size(); ++lStatement)
		{
			const tString& sStatement = vStatements[lStatement];
			tString sTrimmed = Trim(sStatement);

			//Version and extensions are replaced by the prelude
			if(sTrimmed.compare(0,8,"#version")==0 || sTrimmed.compare(0,10,"#extension")==0)
			{
				sBody += NewLinesOf(sStatement);
				continue;
			}

			tString sKeyword, sType;
			std::vector<cParsedDecl> vDecls;
			if(sTrimmed.empty() || sTrimmed[0]=='#' || ParseDeclaration(sTrimmed, sKeyword, sType, vDecls)==false)
			{
				sBody += sStatement;
				continue;
			}

			//Redeclared built-ins (eg "varying vec4 gl_TexCoord[2];") are not needed
			if(vDecls[0].msName.compare(0,3,"gl_")==0)
			{
				sBody += NewLinesOf(sStatement);
				continue;
			}

			////////////////////////
			// Uniform
			if(sKeyword=="uniform")
			{
				eVulkanSamplerType samplerType;
				eVulkanVarType varType;
				if(GetSamplerTypeFromString(sType, &samplerType))
				{
					for(size_t i=0; i<vDecls.size(); ++i)
					{
						if(vDecls[i].mlArraySize > 0){ *apError = "Sampler arrays are not supported: " + vDecls[i].msName; return false;}
						int lMax = bVertex ? kVulkanMaxVertexSamplers : kVulkanMaxFragmentSamplers;
						if((int)apOut->mvSamplers.size() >= lMax){ *apError = "Too many samplers"; return false;}

						cVulkanSamplerVar sampler;
						sampler.msName = vDecls[i].msName;
						sampler.mType = samplerType;
						sampler.mlTempBinding = (bVertex ? kVulkanBinding_VertexSamplers : kVulkanBinding_FragmentSamplers) + (int)apOut->mvSamplers.size();
						apOut->mvSamplers.push_back(sampler);

						sSamplerDecls += "layout(set=0, binding=" + cString::ToString(sampler.mlTempBinding) + ") uniform " +
										GetSamplerDecl(samplerType) + " " + sampler.msName + ";\n";
					}
				}
				else if(GetVarTypeFromString(sType, &varType))
				{
					for(size_t i=0; i<vDecls.size(); ++i)
					{
						vUniformDecls.push_back(vDecls[i]);
						vUniformTypes.push_back(varType);
					}
				}
				else
				{
					*apError = "Unsupported uniform type: " + sType;
					return false;
				}
			}
			////////////////////////
			// Varying
			else if(sKeyword=="varying")
			{
				for(size_t i=0; i<vDecls.size(); ++i)
				{
					cVulkanVaryingVar varying;
					varying.msName = vDecls[i].msName;
					varying.msDecl = sType;
					if(vDecls[i].mlArraySize > 0) varying.msDecl += "[" + cString::ToString(vDecls[i].mlArraySize) + "]";

					int lSlots = GetVaryingSlots(sType) * (vDecls[i].mlArraySize > 0 ? vDecls[i].mlArraySize : 1);
					varying.mlLocation = apRegistry->GetLocation(varying.msName, lSlots);
					apOut->mvVaryings.push_back(varying);
				}
			}
			////////////////////////
			// Attribute (custom vertex attributes, not used by the engine)
			else if(sKeyword=="attribute")
			{
				for(size_t i=0; i<vDecls.size(); ++i)
				{
					sAttribDecls += "layout(location=" + cString::ToString(lAttribLocation++) + ") in " + sType + " " + vDecls[i].msName + ";\n";
				}
			}

			sBody += NewLinesOf(sStatement);
		}

		////////////////////////////////
		// Replace built-ins in the code
		sBody = ReplaceBuiltins(sBody, ctx);
		if(ctx.msError != ""){ *apError = ctx.msError; return false;}

		//Wrapper needs
		if(bVertex)
		{
			ctx.mvBuiltinUsed[eVulkanBuiltin_ClipPlanes] = true;
			ctx.mvBuiltinUsed[eVulkanBuiltin_ClipEnable] = true;
			//Clip vertex if the shader does not write one: eye space position
			if(ctx.mbUsesClipVertex==false && (ctx.mlAttributeMask & (1<<kVulkanAttrib_Position)))
				ctx.mvBuiltinUsed[eVulkanBuiltin_ModelViewMatrix] = true;
		}
		else
		{
			ctx.mvBuiltinUsed[eVulkanBuiltin_AlphaTest] = true;
		}

		////////////////////////////////
		// Built-in varyings
		for(size_t i=0; i<ctx.mvBuiltinVaryings.size(); ++i)
		{
			cVulkanVaryingVar varying;
			varying.msName = ctx.mvBuiltinVaryings[i];
			varying.msDecl = "vec4";
			varying.mlLocation = apRegistry->GetLocation(varying.msName, 1);
			apOut->mvVaryings.push_back(varying);
		}

		//Extra outputs the fragment shader needs
		if(bVertex && apExtraOutputs)
		{
			for(size_t i=0; i<apExtraOutputs->size(); ++i)
			{
				bool bFound = false;
				for(size_t j=0; j<apOut->mvVaryings.size(); ++j) if(apOut->mvVaryings[j].msName == (*apExtraOutputs)[i].msName) bFound = true;
				if(bFound==false) apOut->mvVaryings.push_back((*apExtraOutputs)[i]);
			}
		}

		////////////////////////////////
		// Uniform block layout: built-ins, then the shader's own uniforms
		int lOffset = 0;
		tString sBlockMembers;
		for(int i=0; i<eVulkanBuiltin_LastEnum; ++i)
		{
			if(ctx.mvBuiltinUsed[i]==false) continue;
			apOut->mvBuiltinOffset[i] = lOffset;
			sBlockMembers += "\tlayout(offset=" + cString::ToString(lOffset) + ") " + gvBuiltinDecls[i] + ";\n";
			lOffset += gvBuiltinSizes[i];
		}

		for(size_t i=0; i<vUniformDecls.size(); ++i)
		{
			cVulkanUniformVar var;
			var.msName = vUniformDecls[i].msName;
			var.mType = vUniformTypes[i];
			var.mlArraySize = vUniformDecls[i].mlArraySize;

			int lSize, lAlign;
			GetStd140SizeAndAlign(var.mType, &lSize, &lAlign);
			if(var.mlArraySize > 0)
			{
				var.mlArrayStride = RoundUp(lSize, 16);
				lSize = var.mlArrayStride * var.mlArraySize;
				lAlign = 16;
			}
			else
			{
				var.mlArrayStride = 0;
			}

			lOffset = RoundUp(lOffset, lAlign);
			var.mlOffset = lOffset;
			lOffset += lSize;

			var.mbHasInit = vUniformDecls[i].msInit != "";
			for(int j=0; j<16; ++j) var.mvInit[j] = 0;
			if(var.mbHasInit) ParseInitValues(vUniformDecls[i].msInit, var.mvInit, 16);

			apOut->mvUniforms.push_back(var);

			tString sTypeName;
			static const char* vNames[eVulkanVarType_LastEnum] = {
				"float","vec2","vec3","vec4","int","ivec2","ivec3","ivec4","bool","bvec2","bvec3","bvec4","mat2","mat3","mat4"};
			sBlockMembers += "\tlayout(offset=" + cString::ToString(var.mlOffset) + ") " + vNames[var.mType] + " " + var.msName;
			if(var.mlArraySize > 0) sBlockMembers += "[" + cString::ToString(var.mlArraySize) + "]";
			sBlockMembers += ";\n";
		}
		apOut->mlUniformBlockSize = RoundUp(lOffset, 16);
		apOut->mlAttributeMask = ctx.mlAttributeMask;

		////////////////////////////////
		// Build the shader
		tString& sOut = apOut->msSource;
		sOut = gsPrelude;

		//Uniform block
		if(apOut->mlUniformBlockSize > 0)
		{
			sOut += "layout(std140, row_major, set=0, binding=" +
					cString::ToString(bVertex ? kVulkanBinding_VertexUniforms : kVulkanBinding_FragmentUniforms) +
					") uniform " + (bVertex ? "hplVertexUniforms" : "hplFragmentUniforms") + "\n{\n" + sBlockMembers + "};\n";
		}

		sOut += sSamplerDecls;

		//Rect projection helpers
		sOut += "vec4 hplRectProj(sampler2D s, vec3 c){ return textureLod(s, c.xy/c.z, 0.0);}\n";
		sOut += "vec4 hplRectProj(sampler2D s, vec4 c){ return textureLod(s, c.xy/c.w, 0.0);}\n";

		//Varyings
		for(size_t i=0; i<apOut->mvVaryings.size(); ++i)
		{
			const cVulkanVaryingVar& varying = apOut->mvVaryings[i];
			tString sType = varying.msDecl;
			tString sArray;
			size_t lBracket = sType.find('[');
			if(lBracket != tString::npos){ sArray = sType.substr(lBracket); sType = sType.substr(0,lBracket);}

			sOut += "layout(location=" + cString::ToString(varying.mlLocation) + ") " + (bVertex ? "out " : "in ") +
					sType + " " + varying.msName + sArray + ";\n";
		}

		if(bVertex)
		{
			//Attributes
			static const char* vAttribs[kVulkanAttrib_Count] = {
				"vec4 hplIn_Position", "vec3 hplIn_Normal", "vec4 hplIn_Color0", "vec4 hplIn_Color1",
				"vec4 hplIn_Texture0", "vec4 hplIn_Texture1", "vec4 hplIn_Texture2", "vec4 hplIn_Texture3", "vec4 hplIn_Texture4"};
			for(int i=0; i<kVulkanAttrib_Count; ++i)
			{
				if(ctx.mlAttributeMask & (1<<i))
					sOut += "layout(location=" + cString::ToString(i) + ") in " + vAttribs[i] + ";\n";
			}
			sOut += sAttribDecls;

			sOut += "invariant gl_Position;\n";
			sOut += "out float gl_ClipDistance[4];\n";
			sOut += "vec4 hplClipVertex;\n";
			if(ctx.mvBuiltinUsed[eVulkanBuiltin_ModelViewProjectionMatrix] && (ctx.mlAttributeMask & (1<<kVulkanAttrib_Position)))
				sOut += "vec4 hplFTransform(){ return hpl_ModelViewProjectionMatrix * hplIn_Position;}\n";
		}
		else
		{
			for(int i=0; i<kVulkanMaxFragmentOutputs; ++i)
				sOut += "layout(location=" + cString::ToString(i) + ") out vec4 hplOut" + cString::ToString(i) + ";\n";
			sOut += "vec4 hplFragColor;\n";
			sOut += "vec4 hplFragData[" + cString::ToString(kVulkanMaxFragmentOutputs) + "];\n";
		}

		//The shader itself, "#line 1" so errors point at the original lines
		sOut += "#line 1\n";
		sOut += sBody;
		sOut += "\n";

		////////////////////////////////
		// Wrapper main
		if(bVertex)
		{
			sOut += "void main()\n{\n";
			sOut += "\thplClipVertex = vec4(0.0);\n";
			sOut += "\thplUserMain();\n";
			if(ctx.mbUsesClipVertex)
				sOut += "\tvec4 vClipVertex = hplClipVertex;\n";
			else if(ctx.mlAttributeMask & (1<<kVulkanAttrib_Position))
				sOut += "\tvec4 vClipVertex = hpl_ModelViewMatrix * hplIn_Position;\n";
			else
				sOut += "\tvec4 vClipVertex = gl_Position;\n";
			sOut += "\tfor(int i=0; i<4; ++i) gl_ClipDistance[i] = hpl_ClipEnable[i] > 0.5 ? dot(vClipVertex, hpl_ClipPlanes[i]) : 1.0;\n";
			//OpenGL depth range -1..1 to Vulkan 0..1
			sOut += "\tgl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;\n";
			sOut += "}\n";
		}
		else
		{
			sOut += "void main()\n{\n";
			sOut += "\thplFragColor = vec4(0.0);\n";
			sOut += "\tfor(int i=0; i<" + cString::ToString(kVulkanMaxFragmentOutputs) + "; ++i) hplFragData[i] = vec4(0.0);\n";
			sOut += "\thplUserMain();\n";

			tString sColor0 = ctx.mbUsesFragColor ? "hplFragColor" : "hplFragData[0]";

			//Alpha test (fixed function in OpenGL), func is eAlphaTestFunc
			sOut += "\tif(hpl_AlphaTest.x > 0.5)\n\t{\n";
			sOut += "\t\tfloat a = " + sColor0 + ".a;\n";
			sOut += "\t\tfloat r = hpl_AlphaTest.z;\n";
			sOut += "\t\tint f = int(hpl_AlphaTest.y);\n";
			sOut += "\t\tbool bPass = f==1 ? a<r : f==2 ? a<=r : f==3 ? a>r : f==4 ? a>=r : f==5 ? a==r : f==6 ? a!=r : f==7;\n";
			sOut += "\t\tif(!bPass) discard;\n";
			sOut += "\t}\n";

			//gl_FragColor goes to all draw buffers
			for(int i=0; i<kVulkanMaxFragmentOutputs; ++i)
			{
				tString sSrc = ctx.mbUsesFragColor ? tString("hplFragColor") : "hplFragData[" + cString::ToString(i) + "]";
				sOut += "\thplOut" + cString::ToString(i) + " = " + sSrc + ";\n";

				//Buffers with 8 bits do this before blending, float buffers do not and would get negative light. Values above one are kept.
				sOut += "\tif(hpl_AlphaTest.w > 0.5) hplOut" + cString::ToString(i) + " = clamp(" + sSrc + ", vec4(0.0), vec4(65504.0, 65504.0, 65504.0, 1.0));\n";
			}
			sOut += "}\n";
		}

		return true;
	}

	//-----------------------------------------------------------------------

}
