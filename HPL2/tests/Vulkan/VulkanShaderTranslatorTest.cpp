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

//Translates every game shader (GLSL 1.20) to Vulkan GLSL and compiles it to SPIR-V.
//Usage: VulkanShaderTranslatorTest <game folder> <output folder>
//Each shader is preprocessed with no options, each option alone and all options. The preprocessed
//originals are written to <output>/orig so they can be checked with glslangValidator, and the
//results to <output>/results.csv. Game shaders are only read, never copied anywhere else.

#include "impl/vulkan/VulkanShaderTranslator.h"
#include "impl/vulkan/VulkanShaderCompiler.h"
#include "system/PreprocessParser.h"
#include "system/LowLevelSystem.h"
#include "system/String.h"
#include "system/Platform.h"

#include <cstdio>
#include <set>
#include <windows.h>

using namespace hpl;

int hplMain(const tString &asCommandLine){ return 0;}

//-----------------------------------------------------------------------

static void ListGlslFiles(const tString& asDir, tStringVec& avFiles)
{
	WIN32_FIND_DATAA findData;
	HANDLE hFind = FindFirstFileA((asDir + "\\*.glsl").c_str(), &findData);
	if(hFind == INVALID_HANDLE_VALUE) return;
	do
	{
		avFiles.push_back(asDir + "\\" + findData.cFileName);
	}
	while(FindNextFileA(hFind, &findData));
	FindClose(hFind);
}

//Names used in @ifdef / @elseif and $Variables
static void GetShaderVars(const tString& asData, std::set<tString>& aDefines, std::set<tString>& aValues)
{
	tStringVec vLines;
	tString sSep = "\n";
	cString::GetStringVec(asData, vLines, &sSep);
	for(size_t i=0; i<vLines.size(); ++i)
	{
		const tString& sLine = vLines[i];
		size_t lPos = sLine.find("@ifdef");
		size_t lLen = 6;
		if(lPos == tString::npos){ lPos = sLine.find("@elseif"); lLen = 7;}
		if(lPos != tString::npos)
		{
			tStringVec vWords;
			tString sCond = sLine.substr(lPos+lLen);
			tString sWordSep = " \t\r()&|!";
			cString::GetStringVec(sCond, vWords, &sWordSep);
			for(size_t j=0; j<vWords.size(); ++j) if(vWords[j]!="") aDefines.insert(vWords[j]);
		}

		size_t lDollar = sLine.find('$');
		while(lDollar != tString::npos)
		{
			size_t lEnd = lDollar+1;
			while(lEnd < sLine.size() && (isalnum((unsigned char)sLine[lEnd]) || sLine[lEnd]=='_')) ++lEnd;
			if(lEnd > lDollar+1) aValues.insert(sLine.substr(lDollar+1, lEnd-lDollar-1));
			lDollar = sLine.find('$', lEnd);
		}
	}
}

//-----------------------------------------------------------------------

int main(int argc, char *argv[])
{
	if(argc < 3)
	{
		printf("Usage: VulkanShaderTranslatorTest <game folder> <output folder>\n");
		return 2;
	}
	tString sGame = argv[1];
	tString sOut = argv[2];
	CreateDirectoryA(sOut.c_str(), NULL);
	CreateDirectoryA((sOut + "\\orig").c_str(), NULL);

	SetLogFile(cString::To16Char(sOut + "\\translator_test.log"));

	tStringVec vFiles;
	ListGlslFiles(sGame + "\\core\\shaders", vFiles);
	ListGlslFiles(sGame + "\\shaders", vFiles);

	cVulkanVaryingRegistry registry;
	cVulkanShaderCompiler compiler;
	cPreprocessParser parser;
	parser.GetEnvVarContainer()->Add("ShaderModel_2");
	parser.GetEnvVarContainer()->Add("ShaderModel_3");
	parser.GetEnvVarContainer()->Add("ShaderModel_4");

	FILE *pResults = fopen((sOut + "\\results.csv").c_str(), "w");
	fprintf(pResults, "file,variant,translated,compiled,error\n");

	int lTotal=0, lCompiled=0, lFailed=0;

	for(size_t lFile=0; lFile<vFiles.size(); ++lFile)
	{
		tString sFileName = cString::GetFileName(vFiles[lFile]);
		//Helpers are only included by other shaders
		if(sFileName.compare(0,7,"helper_")==0) continue;

		eGpuShaderType type;
		if(sFileName.find("_vtx.glsl") != tString::npos)		type = eGpuShaderType_Vertex;
		else if(sFileName.find("_frag.glsl") != tString::npos)	type = eGpuShaderType_Fragment;
		else continue;

		tWString sPath = cString::To16Char(vFiles[lFile]);
		unsigned int lSize = cPlatform::GetFileSize(sPath);
		tString sData; sData.resize(lSize);
		cPlatform::CopyFileToBuffer(sPath, &sData[0], lSize);

		std::set<tString> setDefines, setValues;
		GetShaderVars(sData, setDefines, setValues);

		//Variants: none, each define alone, all
		std::vector<tStringVec> vVariants;
		vVariants.push_back(tStringVec());
		for(std::set<tString>::iterator it = setDefines.begin(); it != setDefines.end(); ++it)
		{
			tStringVec vOne; vOne.push_back(*it);
			vVariants.push_back(vOne);
		}
		if(setDefines.size() > 1) vVariants.push_back(tStringVec(setDefines.begin(), setDefines.end()));

		for(size_t lVariant=0; lVariant<vVariants.size(); ++lVariant)
		{
			cParserVarContainer vars;
			for(std::set<tString>::iterator it = setValues.begin(); it != setValues.end(); ++it) vars.Add(*it, 4);
			tString sVariantName = "none";
			if(lVariant>0) sVariantName = vVariants[lVariant].size()==1 ? vVariants[lVariant][0] : "all";
			for(size_t i=0; i<vVariants[lVariant].size(); ++i) vars.Add(vVariants[lVariant][i]);

			tString sParsed;
			parser.Parse(&sData, &sParsed, &vars, cString::GetFilePathW(sPath));

			//Original, for glslangValidator
			tString sOrigName = sOut + "\\orig\\" + cString::SetFileExt(sFileName,"") + "__" + sVariantName +
								(type == eGpuShaderType_Vertex ? ".vert" : ".frag");
			FILE *pOrig = fopen(sOrigName.c_str(), "wb");
			if(pOrig){ fwrite(sParsed.c_str(), 1, sParsed.size(), pOrig); fclose(pOrig);}

			++lTotal;
			cVulkanShaderTranslation translation;
			tString sError;
			bool bTranslated = cVulkanShaderTranslator::Translate(sParsed, type, &registry, NULL, &translation, &sError);
			bool bCompiled = false;
			if(bTranslated)
			{
				tSpirvVec vSpirv;
				bCompiled = compiler.Compile(translation.msSource, type, sFileName, vSpirv, &sError);
				if(bCompiled==false)
				{
					//Keep the translated source of failures for inspection
					FILE *pFail = fopen((sOrigName + ".vk.glsl").c_str(), "wb");
					if(pFail){ fwrite(translation.msSource.c_str(), 1, translation.msSource.size(), pFail); fclose(pFail);}
				}
			}

			if(bCompiled) ++lCompiled; else ++lFailed;

			//First line of the error only
			size_t lNewLine = sError.find('\n');
			if(lNewLine != tString::npos) sError = sError.substr(0, lNewLine);
			for(size_t i=0; i<sError.size(); ++i) if(sError[i]==',') sError[i]=';';

			fprintf(pResults, "%s,%s,%d,%d,%s\n", sFileName.c_str(), sVariantName.c_str(), bTranslated?1:0, bCompiled?1:0, sError.c_str());
		}
	}
	fclose(pResults);

	printf("Shaders: %d, compiled: %d, failed: %d\n", lTotal, lCompiled, lFailed);
	printf("Varying locations used: %d\n", registry.GetUsedLocations());
	return 0;
}
