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

namespace hpl {

	class iTexture;
	class iFrameBuffer;
	class iLight;

	//-----------------------------------------

	/**
	 * Light types written to the GPU light packet. Point/spot/box match eLightType.
	 */
	enum eLightingLightType
	{
		eLightingLightType_Point,
		eLightingLightType_Spot,
		eLightingLightType_Box,
		eLightingLightType_Directional,
	};

	//-----------------------------------------

	/**
	 * One renderer-side copy of a scene light. Gameplay light fields are only read, never written.
	 * 20 floats, 80 bytes, every vector 16 byte aligned. Matches the GLSL std430 layout.
	 */
	class cLightingLight
	{
	public:
		float mvPositionRadius[4];		//xyz world position, w radius
		float mvDirectionHalfAngle[4];	//xyz normalized direction, w cos(half FOV) for spots
		float mvDiffuse[4];				//rgba diffuse color
		float mvParams[4];				//x source radius, y eLightingLightType, z cast shadows, w unused
		float mvBoxExtents[4];			//xyz half extents for box lights, w unused
	};

	//-----------------------------------------

	/**
	 * One world-space triangle of the static scene geometry, used to build the lighting BVH.
	 */
	class cLightingTriangle
	{
	public:
		float mvP0[3];
		float mvP1[3];
		float mvP2[3];
		float mvAlbedo[3];	//approximate surface reflectance (average material diffuse color)
	};

	//-----------------------------------------

	/**
	 * Per-frame camera and screen data handed to the lighting system together with the G-buffer.
	 */
	class cLightingFrame
	{
	public:
		float mvView[16];		//row major, as cMatrixf
		float mvProjection[16];	//row major, as cMatrixf
		float mfNearPlane;
		float mfFarPlane;
		int mlScreenWidth;
		int mlScreenHeight;
		float mvInvView[16];	//row major inverse view, as cMatrixf
		float mvCameraPos[4];	//xyz world camera position
	};

	//-----------------------------------------

	/**
	 * Engine-owned lighting passes (world-space GI, optional ray traced shadows). The backend
	 * implements it; iLowLevelGraphics::GetLighting returns NULL when there is none (e.g. OpenGL).
	 */
	class iLighting
	{
	public:
		virtual ~iLighting(){}

		virtual bool IsAvailable() = 0;

		/**
		 * True when point lights can be rendered with ray traced shadows by the lighting layer
		 * (hardware ray query and the direct point shadow pass are available).
		 */
		virtual bool SupportsRayTracedPointLights() = 0;

		/**
		 * Falloff lookup texture (core_falloff_linear) used by the handled point lights.
		 */
		virtual void SetPointFalloffTexture(iTexture *apTexture) = 0;

		/**
		 * Start of a main-viewport frame. Clears the collected lights.
		 */
		virtual void BeginFrame() = 0;

		/**
		 * Adds a renderer-side copy of a scene light for this frame.
		 */
		virtual void AddLight(const cLightingLight &aLight) = 0;

		/**
		 * Replaces the static world geometry used for ray traversal (map load / world change).
		 * The triangles are copied; the caller may free them after the call.
		 */
		virtual void SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleCount) = 0;

		/**
		 * Replaces the dynamic world geometry (moving objects) used for ray traversal. Called at
		 * most every few frames; an empty list removes the dynamic geometry.
		 */
		virtual void SetDynamicGeometry(const cLightingTriangle *apTriangles, int alTriangleCount) = 0;

		/**
		 * G-buffer and camera data are ready, called after the G-buffer pass and before direct light
		 * accumulation. apGBufferTextures are the four deferred G-buffer textures.
		 */
		virtual void SetGBuffer(	const cLightingFrame &aFrame,
									const iTexture *apGBufferTextures[4],
									iFrameBuffer *apGBufferFrameBuffer,
									iFrameBuffer *apAccumBuffer) = 0;

		/**
		 * Called after direct lights have been accumulated into the accumulation buffer.
		 */
		virtual void RenderFrame() = 0;
	};

	//-----------------------------------------

};
#endif // HPL_LIGHTING_H
