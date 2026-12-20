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
#ifndef HPL_LIGHTING_TEST_SCENE_H
#define HPL_LIGHTING_TEST_SCENE_H

//A hall with pillars, moving boxes and lights, and the G-buffer a camera in it would see.
//The G-buffer is made on the CPU, so the lighting layer can be tested without the game.

#include "impl/vulkan/LowLevelGraphicsVulkan.h"
#include "impl/vulkan/VulkanBvh.h"
#include "graphics/Lighting.h"
#include "graphics/Bitmap.h"
#include "graphics/Texture.h"
#include "graphics/FrameBuffer.h"
#include "math/Math.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace hpl;

class cLightingTestObject
{
public:
	cVector3f mvPos;
	float mfSize;
};

class cLightingTestScene
{
public:
	cLightingTestScene() : mlShadowLights(-1), mvCamera(0, 1.7f, 15), mpAccumBuffer(NULL), mpScreenTexture(NULL), mpScreenBuffer(NULL), mpFalloff(NULL), mlWidth(0), mlHeight(0)
	{
		for(int i=0; i<4; ++i) mvGBuffer[i] = NULL;
	}

	//////////////////////////////////
	// Geometry

	//A flat patch split into alU x alV quads. The normal is avU x avV
	static void AddPatch(std::vector<cLightingTriangle>& avTris, const cVector3f& avPos, const cVector3f& avU, const cVector3f& avV,
						 int alU, int alV, const cColor& aColor)
	{
		for(int u=0; u<alU; ++u)
		for(int v=0; v<alV; ++v)
		{
			cVector3f vP0 = avPos + avU*((float)u/alU) + avV*((float)v/alV);
			cVector3f vU = avU*(1.0f/alU);
			cVector3f vV = avV*(1.0f/alV);
			AddTriangle(avTris, vP0, vP0+vU, vP0+vU+vV, aColor);
			AddTriangle(avTris, vP0, vP0+vU+vV, vP0+vV, aColor);
		}
	}

	static void AddTriangle(std::vector<cLightingTriangle>& avTris, const cVector3f& avP0, const cVector3f& avP1, const cVector3f& avP2, const cColor& aColor)
	{
		cLightingTriangle tri;
		memset(&tri, 0, sizeof(tri));
		for(int i=0; i<3; ++i){ tri.mvP0[i] = avP0.v[i]; tri.mvP1[i] = avP1.v[i]; tri.mvP2[i] = avP2.v[i]; }
		tri.mvAlbedo[0] = aColor.r; tri.mvAlbedo[1] = aColor.g; tri.mvAlbedo[2] = aColor.b;
		tri.mbCastShadows = true;
		avTris.push_back(tri);
	}

	static void AddBox(std::vector<cLightingTriangle>& avTris, const cVector3f& avMin, const cVector3f& avMax, int alSplit, const cColor& aColor)
	{
		cVector3f vS = avMax - avMin;
		cVector3f vX(vS.x,0,0), vY(0,vS.y,0), vZ(0,0,vS.z);
		AddPatch(avTris, avMin, vZ, vY, alSplit, alSplit, aColor);
		AddPatch(avTris, avMin+vX, vY, vZ, alSplit, alSplit, aColor);
		AddPatch(avTris, avMin, vX, vZ, alSplit, alSplit, aColor);
		AddPatch(avTris, avMin+vY, vZ, vX, alSplit, alSplit, aColor);
		AddPatch(avTris, avMin, vY, vX, alSplit, alSplit, aColor);
		AddPatch(avTris, avMin+vZ, vX, vY, alSplit, alSplit, aColor);
	}

	void CreateHall()
	{
		const cColor stone(0.5f, 0.45f, 0.4f, 1);
		AddPatch(mvStatic, cVector3f(-20,0,-20), cVector3f(0,0,40), cVector3f(40,0,0), 80, 80, stone);
		AddPatch(mvStatic, cVector3f(-20,8,-20), cVector3f(40,0,0), cVector3f(0,0,40), 80, 80, stone);
		AddPatch(mvStatic, cVector3f(-20,0,-20), cVector3f(0,8,0), cVector3f(0,0,40), 16, 80, cColor(0.6f,0.2f,0.2f,1));
		AddPatch(mvStatic, cVector3f(20,0,-20), cVector3f(0,0,40), cVector3f(0,8,0), 80, 16, cColor(0.2f,0.2f,0.6f,1));
		AddPatch(mvStatic, cVector3f(-20,0,-20), cVector3f(40,0,0), cVector3f(0,8,0), 80, 16, stone);
		AddPatch(mvStatic, cVector3f(-20,0,20), cVector3f(0,8,0), cVector3f(40,0,0), 16, 80, stone);
		for(int x=0; x<6; ++x)
		for(int z=0; z<6; ++z)
		{
			cVector3f vPos(-15.0f + 6*x, 0, -15.0f + 6*z);
			AddBox(mvStatic, vPos - cVector3f(0.4f,0,0.4f), vPos + cVector3f(0.4f,8,0.4f), 12, stone);

			cLightingLight light;
			memset(&light, 0, sizeof(light));
			light.mvPositionRadius[0] = vPos.x + 3; light.mvPositionRadius[1] = 2.5f; light.mvPositionRadius[2] = vPos.z + 3; light.mvPositionRadius[3] = 7;
			light.mvDirectionHalfAngle[3] = -1;
			light.mvDiffuse[0] = 1.0f; light.mvDiffuse[1] = 0.7f; light.mvDiffuse[2] = 0.4f; light.mvDiffuse[3] = 0.5f;
			light.mvParams[0] = 0.05f;	//Same as the default of iLight
			light.mvParams[1] = (float)eLightingLightType_Point;
			memcpy(light.mvShadowSource, light.mvPositionRadius, sizeof(float)*3);
			light.mvShadowSource[3] = 0.15f;
			mvLights.push_back(light);
		}
		AddBox(mvBox, cVector3f(-0.5f,-0.5f,-0.5f), cVector3f(0.5f,0.5f,0.5f), 7, cColor(0.4f,0.3f,0.2f,1));
		for(int i=0; i<40; ++i)
		{
			cLightingTestObject object;
			object.mvPos = cVector3f(-18.0f + 4.1f*(i%9), 0.5f, -17.0f + 7.3f*(i/9));
			object.mfSize = 0.8f;
			mvObjects.push_back(object);
		}
	}

	/**
	 * Loads a scene without moving objects: number of triangles, shadow lights and direct lights, then the corners of the triangles,
	 * and then the lights as cLightingLight.
	 */
	bool LoadScene(const char *apFile)
	{
		FILE *pFile = fopen(apFile, "rb");
		if(pFile==NULL) return false;

		int vNum[3] = {0,0,0};
		bool bOk = fread(vNum, sizeof(int), 3, pFile) == 3;
		for(int i=0; bOk && i<vNum[0]; ++i)
		{
			cVector3f vPos[3];
			for(int j=0; j<3; ++j) bOk = bOk && fread(vPos[j].v, sizeof(float), 3, pFile) == 3;
			AddTriangle(mvStatic, vPos[0], vPos[1], vPos[2], cColor(0.5f, 0.45f, 0.4f, 1));
		}
		for(int i=0; bOk && i<vNum[1]+vNum[2]; ++i)
		{
			cLightingLight light;
			bOk = fread(&light, sizeof(light), 1, pFile) == 1;
			mvLights.push_back(light);
		}
		fclose(pFile);

		mlShadowLights = vNum[1];
		AddBox(mvBox, cVector3f(-0.5f,-0.5f,-0.5f), cVector3f(0.5f,0.5f,0.5f), 1, cColor(0.4f,0.3f,0.2f,1));
		return bOk;
	}

	//////////////////////////////////
	// What the camera sees. It looks along -z with 90 degrees horizontal FOV

	void CreateGBuffer(cLowLevelGraphicsVulkan *apGfx, int alWidth, int alHeight)
	{
		mlWidth = alWidth; mlHeight = alHeight;

		std::vector<cVulkanBvhTriangle> vTris(mvStatic.size());
		for(size_t i=0; i<mvStatic.size(); ++i)
		{
			memset(&vTris[i], 0, sizeof(vTris[i]));
			memcpy(vTris[i].mvP0, mvStatic[i].mvP0, 12); memcpy(vTris[i].mvP1, mvStatic[i].mvP1, 12); memcpy(vTris[i].mvP2, mvStatic[i].mvP2, 12);
			vTris[i].mvP0[3] = mvStatic[i].mvAlbedo[0]; vTris[i].mvP1[3] = mvStatic[i].mvAlbedo[1]; vTris[i].mvP2[3] = mvStatic[i].mvAlbedo[2];
		}
		cVulkanBvh bvh;
		bvh.Build(&vTris[0], (int)vTris.size());

		std::vector<unsigned char> vDiffuse(alWidth*alHeight*4), vNormal(alWidth*alHeight*4), vDepth(alWidth*alHeight*4);
		const float fAspect = (float)alHeight/alWidth;
		for(int y=0; y<alHeight; ++y)
		for(int x=0; x<alWidth; ++x)
		{
			cVector3f vFar(((x+0.5f)/alWidth*2-1)*kfFarPlane, ((y+0.5f)/alHeight*2-1)*kfFarPlane*fAspect, -kfFarPlane);
			float fLength = vFar.Length();
			cVector3f vDir = vFar / fLength;
			float fT=0; int lTri=-1;
			int lIdx = (y*alWidth + x)*4;
			if(bvh.TraceRay(mvCamera.v, vDir.v, fLength, &fT, &lTri)==false) continue;

			const cVulkanBvhTriangle& tri = bvh.GetTriangles()[lTri];
			cVector3f vP0(tri.mvP0[0],tri.mvP0[1],tri.mvP0[2]), vP1(tri.mvP1[0],tri.mvP1[1],tri.mvP1[2]), vP2(tri.mvP2[0],tri.mvP2[1],tri.mvP2[2]);
			cVector3f vNrm = cMath::Vector3Cross(vP1-vP0, vP2-vP0);
			vNrm.Normalize();
			if(cMath::Vector3Dot(vNrm, vDir) > 0) vNrm = vNrm * -1.0f;
			const float vAlbedo[3] = { tri.mvP0[3], tri.mvP1[3], tri.mvP2[3] };
			for(int i=0; i<3; ++i)
			{
				vDiffuse[lIdx+i] = (unsigned char)(vAlbedo[i]*255 + 0.5f);
				vNormal[lIdx+i] = (unsigned char)((vNrm.v[i]*0.5f + 0.5f)*255 + 0.5f);
			}
			vNormal[lIdx+3] = 60;
			vDepth[lIdx+3] = 100;

			//Packed like the G-buffer shaders do it
			float fDepth = fT / fLength;
			float fX = fDepth, fY = fDepth*255, fZ = fDepth*65025;
			fX -= floorf(fX); fY -= floorf(fY); fZ -= floorf(fZ);
			vDepth[lIdx+0] = (unsigned char)((fX - fY/255)*255 + 0.5f);
			vDepth[lIdx+1] = (unsigned char)((fY - fZ/255)*255 + 0.5f);
			vDepth[lIdx+2] = (unsigned char)(fZ*255 + 0.5f);
		}

		mvGBuffer[0] = CreateTarget(apGfx, &vDiffuse[0]);
		mvGBuffer[1] = CreateTarget(apGfx, &vNormal[0]);
		mvGBuffer[2] = CreateTarget(apGfx, &vDepth[0]);
		mvGBuffer[3] = CreateTarget(apGfx, NULL, ePixelFormat_RGBA16);
		mpAccumBuffer = apGfx->CreateFrameBuffer("Accum");
		mpAccumBuffer->SetTexture2D(0, mvGBuffer[3]);
		mpAccumBuffer->CompileAndValidate();

		mpScreenTexture = CreateTarget(apGfx, NULL);
		mpScreenBuffer = apGfx->CreateFrameBuffer("Screen");
		mpScreenBuffer->SetTexture2D(0, mpScreenTexture);
		mpScreenBuffer->CompileAndValidate();

		unsigned char vFalloff[256*4];
		for(int i=0; i<256; ++i) for(int c=0; c<4; ++c) vFalloff[i*4+c] = (unsigned char)(255 - i);
		mpFalloff = apGfx->CreateTexture("core_falloff_linear", eTextureType_1D, eTextureUsage_Normal);
		mpFalloff->SetUseMipMaps(false);
		mpFalloff->CreateFromRawData(cVector3l(256,1,1), ePixelFormat_RGBA, vFalloff);
		mpFalloff->SetWrapSTR(eTextureWrap_ClampToEdge);
	}

	void Destroy(cLowLevelGraphicsVulkan *apGfx)
	{
		if(mpAccumBuffer) hplDelete(mpAccumBuffer);
		if(mpScreenBuffer) hplDelete(mpScreenBuffer);
		if(mpScreenTexture) hplDelete(mpScreenTexture);
		if(mpFalloff) hplDelete(mpFalloff);
		for(int i=0; i<4; ++i) if(mvGBuffer[i]) hplDelete(mvGBuffer[i]);
	}

	void GetFrame(cLightingFrame *apFrame)
	{
		memset(apFrame, 0, sizeof(cLightingFrame));
		apFrame->mvProjection[0] = 1;
		apFrame->mvProjection[5] = (float)mlWidth/mlHeight;
		for(int i=0; i<4; ++i) apFrame->mvInvView[i*5] = 1;
		for(int i=0; i<3; ++i)
		{
			apFrame->mvInvView[i*4+3] = mvCamera.v[i];
			apFrame->mvCameraPos[i] = mvCamera.v[i];
		}
		apFrame->mfFarPlane = kfFarPlane;
		apFrame->mlScreenWidth = mlWidth;
		apFrame->mlScreenHeight = mlHeight;
	}

	//////////////////////////////////
	// One frame like the renderer does it. All objects move, and so does the probe grid

	void Render(cLowLevelGraphicsVulkan *apGfx, int alFrame)
	{
		iLighting *pLighting = apGfx->GetLighting();
		if(alFrame==0) pLighting->SetStaticGeometry(&mvStatic[0], (int)mvStatic.size());

		pLighting->BeginFrame();

		////////////////////////////
		// Objects, all with the same mesh
		if(mvBoxIndices.empty()) for(size_t i=0; i<mvBox.size()*3; ++i) mvBoxIndices.push_back((unsigned int)i);
		cLightingMesh mesh;
		memset(&mesh, 0, sizeof(mesh));
		mesh.mlId = 1;
		if(mvBoxPositions.empty())
		{
			for(size_t i=0; i<mvBox.size(); ++i)
			{
				mvBoxPositions.insert(mvBoxPositions.end(), mvBox[i].mvP0, mvBox[i].mvP0 + 3);
				mvBoxPositions.insert(mvBoxPositions.end(), mvBox[i].mvP1, mvBox[i].mvP1 + 3);
				mvBoxPositions.insert(mvBoxPositions.end(), mvBox[i].mvP2, mvBox[i].mvP2 + 3);
			}
		}
		mesh.mpPositions = &mvBoxPositions[0];
		mesh.mlPositionStride = 3;
		mesh.mlVertexNum = (int)mvBoxIndices.size();
		mesh.mpIndices = &mvBoxIndices[0];
		mesh.mlIndexNum = (int)mvBoxIndices.size();
		memcpy(mesh.mvAlbedo, mvBox[0].mvAlbedo, sizeof(mesh.mvAlbedo));
		for(size_t i=0; i<mvObjects.size(); ++i)
		{
			cMatrixf mtxWorld = cMath::MatrixRotateY(alFrame*0.01f);
			mtxWorld.SetTranslation(mvObjects[i].mvPos);
			pLighting->AddObject(mesh, mtxWorld, true);
		}

		////////////////////////////
		// Lights, 8 of them with shadows. With physical light all are flames and 16 have shadows.
		const bool bPhysical = pLighting->GetSettings().mbPhysicalLight;
		for(size_t i=0; i<mvLights.size(); ++i)
		{
			cLightingLight light = mvLights[i];
			if(mlShadowLights >= 0)
			{
				if((int)i < mlShadowLights)	pLighting->AddShadowLight(light);
				else						pLighting->AddDirectLight(light);
				continue;
			}
			int lX = (int)i/6, lZ = (int)i%6;
			if(bPhysical)
			{
				light.mvPositionRadius[3] *= 1.6f;
				light.mvParams[1] = (float)eLightingLightType_Flame;
				light.mvParams[2] = 1;
				if(lX>=1 && lX<=4 && lZ>=2)	pLighting->AddShadowLight(light);
				else						pLighting->AddDirectLight(light);
			}
			else if(lX>=1 && lX<=4 && lZ>=3 && lZ<=4)
			{
				light.mvParams[0] = 0.1f;
				light.mvParams[2] = 1;
				pLighting->AddShadowLight(light);
			}
			else pLighting->AddLight(light);
		}

		cLightingFrame frame;
		GetFrame(&frame);
		if(mlShadowLights < 0) frame.mvCameraPos[2] -= alFrame*0.02f;
		iTexture *vGBuffer[4] = { mvGBuffer[0], mvGBuffer[1], mvGBuffer[2], NULL };
		pLighting->RenderFrame(frame, vGBuffer, mpFalloff, mpAccumBuffer);
	}
	static constexpr float kfFarPlane = 100.0f;

	std::vector<cLightingTriangle> mvStatic;
	std::vector<cLightingTriangle> mvBox;		//Object space mesh used by all objects
	std::vector<float> mvBoxPositions;
	std::vector<unsigned int> mvBoxIndices;
	std::vector<cLightingTestObject> mvObjects;
	std::vector<cLightingLight> mvLights;
	int mlShadowLights;							//Negative if the scene was not loaded from a file
	cVector3f mvCamera;

	iTexture *mvGBuffer[4];						//Diffuse, normal, depth and the accumulation buffer
	iFrameBuffer *mpAccumBuffer;
	iTexture *mpScreenTexture;					//Copy of the accumulation buffer with 8 bits
	iFrameBuffer *mpScreenBuffer;
	iTexture *mpFalloff;
	int mlWidth;
	int mlHeight;

	/**
	 * Picture of the accumulation buffer, everything above white is cut off.
	 */
	cBitmap* CreateBitmap(cLowLevelGraphicsVulkan *apGfx)
	{
		apGfx->SetCurrentFrameBuffer(mpAccumBuffer);
		apGfx->CopyFrameBufferToTexure(mpScreenTexture, 0, cVector2l(mlWidth,mlHeight), 0);
		apGfx->SetCurrentFrameBuffer(mpScreenBuffer);
		cBitmap *pBitmap = apGfx->CopyFrameBufferToBitmap();
		apGfx->SetCurrentFrameBuffer(mpAccumBuffer);
		return pBitmap;
	}

private:
	iTexture* CreateTarget(cLowLevelGraphicsVulkan *apGfx, unsigned char *apData, ePixelFormat aFormat=ePixelFormat_RGBA)
	{
		iTexture *pTexture = apGfx->CreateTexture("Target", eTextureType_Rect, eTextureUsage_RenderTarget);
		pTexture->SetUseMipMaps(false);
		pTexture->CreateFromRawData(cVector3l(mlWidth,mlHeight,1), aFormat, apData);
		return pTexture;
	}
};
#endif // HPL_LIGHTING_TEST_SCENE_H
