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

#ifndef HPL_LIGHTING_H
#define HPL_LIGHTING_H

#include "graphics/GraphicsTypes.h"
#include "math/MathTypes.h"

namespace hpl {

	class iTexture;
	class iFrameBuffer;

	//-----------------------------------------

	/**
	 * Light types written to the GPU light data. Point/spot/box match eLightType.
	 */
	enum eLightingLightType
	{
		eLightingLightType_Point,
		eLightingLightType_Spot,
		eLightingLightType_Box,
		eLightingLightType_Directional,
		eLightingLightType_Flame,		//Point light with inverse square falloff, only used with physical light
	};

	enum eLightingQuality
	{
		eLightingQuality_Off,		//Only the original deferred lights
		eLightingQuality_Low,
		eLightingQuality_Medium,
		eLightingQuality_High,
		eLightingQuality_LastEnum,
	};

	//-----------------------------------------

	class cLightingSettings
	{
	public:
		cLightingSettings() :	mQuality(eLightingQuality_Medium), mbShadows(true), mShadowQuality(eShadowMapQuality_Medium),
								mShadowResolution(eShadowMapResolution_High), mbPhysicalLight(true), mfFogStrength(0),
								mbDetailedIndirectLight(false), mbSoftwareRays(false) {}

		eLightingQuality mQuality;					//Indirect light: size of the probe grid, number of rays and screen resolution
		bool mbShadows;								//If there are any ray traced shadows
		eShadowMapQuality mShadowQuality;			//Edges of the ray traced shadows: hard, soft or soft with more rays
		eShadowMapResolution mShadowResolution;		//Screen resolution the shadow rays are traced in
		bool mbPhysicalLight;						//Light comes from the flames of lamps and is added up in linear space. Lights that fake indirect light are toned down.
		float mfFogStrength;						//Haze that glows around flames, 1 is normal and 0 is none. Only with physical light.
		bool mbDetailedIndirectLight;				//Short rays from what is on the screen, for the indirect light that the grid is too coarse for
		bool mbSoftwareRays;						//Do not use ray tracing hardware even if there is any
	};

	//-----------------------------------------

	/**
	 * Copy of a scene light. The gameplay light is only read, never changed.
	 * Same layout as cLight in the shaders, 96 bytes.
	 */
	class cLightingLight
	{
	public:
		float mvPositionRadius[4];		//xyz world position, w radius
		float mvDirectionHalfAngle[4];	//xyz normalized direction, w cos(half FOV) for spots
		float mvDiffuse[4];				//rgba diffuse color. For flames rgb is linear and the light at a distance of one meter
		float mvParams[4];				//x source radius, y eLightingLightType, z shadow strength 0-1 (only used by AddShadowLight), w radius of the ring around mvShadowSource
		float mvBoxExtents[4];			//xyz size of box lights
		float mvShadowSource[4];		//xyz world position that shadows are cast from, w distance from it where nothing casts shadows
	};

	//-----------------------------------------

	/**
	 * A world space triangle of the static geometry. Counter clockwise seen from the front.
	 */
	class cLightingTriangle
	{
	public:
		float mvP0[3];
		float mvP1[3];
		float mvP2[3];
		float mvAlbedo[3];	//Average color of the material
		bool mbCastShadows;
	};

	//-----------------------------------------

	/**
	 * Triangles of a moving object, in object space. The arrays are only read during AddObject.
	 */
	class cLightingMesh
	{
	public:
		unsigned int mlId;			//Objects with the same id share the geometry
		unsigned int mlVersion;		//A new version means that the vertices have moved
		const float *mpPositions;
		int mlPositionStride;		//In floats
		const float *mpNormals;		//3 floats each. Tells the front from the back, may be NULL
		int mlVertexNum;
		const unsigned int *mpIndices;
		int mlIndexNum;
		float mvAlbedo[3];
	};

	//-----------------------------------------

	/**
	 * Camera and screen data of a frame. Matrices are row major like cMatrixf.
	 */
	class cLightingFrame
	{
	public:
		float mvProjection[16];
		float mvInvView[16];
		float mvCameraPos[3];
		float mfFarPlane;
		int mlScreenWidth;
		int mlScreenHeight;
	};

	//-----------------------------------------

	/**
	 * Ray traced lighting on top of the deferred renderer: indirect light and shadows for point lights.
	 * iLowLevelGraphics::GetLighting returns NULL when the backend has none (OpenGL).
	 *
	 * Each frame: BeginFrame, then AddObject, AddLight, AddDirectLight and AddShadowLight for all that is in range,
	 * and RenderFrame when the other lights are in the accumulation buffer.
	 */
	class iLighting
	{
	public:
		virtual ~iLighting(){}

		/**
		 * Can be changed at any time between frames.
		 */
		virtual void SetSettings(const cLightingSettings& aSettings) = 0;
		virtual const cLightingSettings& GetSettings() = 0;

		/**
		 * False when turned off or not supported. Nothing else needs to be called then.
		 */
		virtual bool IsActive() = 0;

		/**
		 * How far from the camera geometry and lights matter.
		 */
		virtual float GetRange() = 0;
		/**
		 * The number of lights AddShadowLight takes each frame. 0 if shadows are turned off.
		 */
		virtual int GetMaxShadowLights() = 0;

		/**
		 * Replaces all geometry, done when the world changes. The triangles are copied.
		 */
		virtual void SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleNum) = 0;

		virtual void BeginFrame() = 0;
		virtual void AddObject(const cLightingMesh& aMesh, const cMatrixf& a_mtxWorld, bool abCastShadows) = 0;
		/**
		 * A light that the deferred renderer draws, only used for indirect light.
		 */
		virtual void AddLight(const cLightingLight& aLight) = 0;
		/**
		 * A point light or flame drawn here without shadows, the deferred renderer must skip it.
		 */
		virtual void AddDirectLight(const cLightingLight& aLight) = 0;
		/**
		 * A point light or flame drawn here with ray traced shadows, the deferred renderer must skip it.
		 */
		virtual void AddShadowLight(const cLightingLight& aLight) = 0;

		/**
		 * Adds the light to the accumulation buffer.
		 * \param apGBufferTextures color, normal, depth and specular (NULL when there are 3 G-buffer textures).
		 * \param apFalloffMap falloff of the shadow lights, must be set even if there are none.
		 */
		virtual void RenderFrame(	const cLightingFrame& aFrame, iTexture *apGBufferTextures[4],
									iTexture *apFalloffMap, iFrameBuffer *apAccumBuffer) = 0;
	};

	//-----------------------------------------

};
#endif // HPL_LIGHTING_H
