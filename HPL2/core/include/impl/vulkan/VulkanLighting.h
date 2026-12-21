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

#ifndef HPL_VULKAN_LIGHTING_H
#define HPL_VULKAN_LIGHTING_H

#include <vulkan/vulkan.h>

#include "graphics/Lighting.h"
#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanCompute.h"
#include "impl/vulkan/VulkanLightingScene.h"

#include <vector>

namespace hpl {

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	enum eLightingPass
	{
		eLightingPass_Geometry,			//Acceleration structures
		eLightingPass_Probes,			//Light that reaches the probes
		eLightingPass_Shadows,			//Shadow rays and filtering
		eLightingPass_Fog,				//Haze around flames
		eLightingPass_Gather,			//Indirect light on the screen
		eLightingPass_Compose,			//Adds the result to the screen
		eLightingPass_LastEnum,
	};

	//-----------------------------------------

	/**
	 * Indirect light from a grid of probes that follows the camera, and ray traced shadows for point lights.
	 *
	 * A few probes are updated each frame with rays against cVulkanLightingScene. The grid is stored in 3D textures
	 * that wrap around, so when it moves only the probes that are new need to be filled in at once.
	 * The haze around flames is made in a fourth of the resolution, also with shadow rays.
	 * Shadow rays are traced in a resolution set by the options, then filtered, and all light is added in one last pass.
	 */
	class cVulkanLighting : public iLighting
	{
	public:
		cVulkanLighting();
		~cVulkanLighting();

		bool Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice);
		void Destroy();

		/////////////// iLighting ///////////////

		void SetSettings(const cLightingSettings& aSettings);
		const cLightingSettings& GetSettings(){ return mSettings;}

		bool IsActive();
		float GetRange();
		int GetMaxShadowLights();

		void SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleNum);

		void BeginFrame();
		void AddObject(const cLightingMesh& aMesh, const cMatrixf& a_mtxWorld, bool abCastShadows);
		void AddLight(const cLightingLight& aLight);
		void AddDirectLight(const cLightingLight& aLight);
		void AddShadowLight(const cLightingLight& aLight);

		void RenderFrame(	const cLightingFrame& aFrame, iTexture *apGBufferTextures[4],
							iTexture *apFalloffMap, iFrameBuffer *apAccumBuffer);

		/////////////// Information ///////////////

		cVulkanLightingScene* GetScene(){ return &mScene;}
		/**
		 * Average GPU time in milliseconds since the static geometry was set, 0 if the GPU has no timers.
		 */
		float GetPassTime(eLightingPass aPass);

	private:
		bool CreatePasses();
		bool CreatePass(cVulkanCompute& aPass, const char *asName, const char **apParts, int alPartNum, const int *apBindings, int alBindingNum);
		void DestroyPasses();

		/**
		 * Creates the images that are missing. They are cleared or written before use, so this can be done at any time.
		 */
		bool CreateProbeImages(VkCommandBuffer aCmd);
		bool CreateShadowImages(VkCommandBuffer aCmd, int alWidth, int alHeight);
		bool CreateFogImages(VkCommandBuffer aCmd, int alWidth, int alHeight);
		bool CreateGatherImages(VkCommandBuffer aCmd, int alWidth, int alHeight);
		void DestroyGatherImages();

		/**
		 * Moves the grid to the camera and makes a list of the probes to update this frame.
		 */
		void UpdateProbeGrid(const float *apCameraPos);

		/**
		 * If there is any haze in this frame.
		 */
		bool HasFog();

		bool SetFrameResources(	cVulkanComputeResources& aResources, const cLightingFrame& aFrame, iTexture *apGBufferTextures[4],
								iTexture *apFalloffMap, iFrameBuffer *apAccumBuffer);
		bool UploadFrameData(cVulkanComputeResources& aResources, const cLightingFrame& aFrame, bool abHasSpecularMap);

		void ReadTimers();
		void LogTimers();
		void WriteTimer(VkCommandBuffer aCmd, int alIdx);

		cLowLevelGraphicsVulkan *mpGfx;
		cVulkanDevice *mpDevice;
		cLightingSettings mSettings;
		bool mbReady;
		bool mbFormatWarned;

		cVulkanLightingScene mScene;
		std::vector<cLightingLight> mvLights;			//Only for indirect light
		std::vector<cLightingLight> mvDirectLights;
		std::vector<cLightingLight> mvShadowLights;

		cVulkanCompute mProbePass;
		cVulkanCompute mShadowPass;
		cVulkanCompute mShadowFilterPass;
		cVulkanCompute mShadowSmoothPass;
		cVulkanCompute mFogPass;
		cVulkanCompute mFogFilterPass;
		cVulkanCompute mGatherPass;
		cVulkanCompute mGatherTemporalPass;
		cVulkanCompute mGatherFilterPass;
		cVulkanCompute mComposePass;

		////////////////////////////
		// Probe grid
		cVulkanComputeImage mvProbeImages[4];
		VkSampler mProbeSampler;
		int mvProbeBase[3];					//Cell of the first probe
		bool mbResetProbes;
		int mlNextProbe;					//Where to continue with the updates next frame
		std::vector<int> mvProbeUpdates;	//4 for each: cell and if it is new

		////////////////////////////
		// Shadows, straight from the rays, filtered and with smooth edges
		cVulkanComputeImage mShadowImage;
		cVulkanComputeImage mFilteredShadowImage;
		cVulkanComputeImage mSmoothShadowImage;
		cVulkanComputeImage mShadowEdgeImage;	//Where there are edges, one pixel for each 8x8
		int mlShadowWidth;
		int mlShadowHeight;

		////////////////////////////
		// Haze around flames, straight from the rays and filtered
		cVulkanComputeImage mFogImage;
		cVulkanComputeImage mFilteredFogImage;
		int mlFogWidth;
		int mlFogHeight;

		////////////////////////////
		// Indirect light on the screen: straight from the rays, this and the last frame of the average, and filtered
		cVulkanComputeImage mGatherImage;
		cVulkanComputeImage mvGatherLightImages[2];
		cVulkanComputeImage mvGatherDistanceImages[2];
		cVulkanComputeImage mFilteredGatherImage;
		int mlGatherWidth;
		int mlGatherHeight;
		int mlGatherImage;					//Which of the two is for this frame
		bool mbGatherUsed;
		unsigned long long mlGatherFrame;	//When the last one was made
		float mvOldView[16];
		float mvOldFarPlane[4];

		////////////////////////////
		// GPU timers
		VkQueryPool mvTimerPools[kVulkanMaxFramesInFlight];
		bool mvTimersWritten[kVulkanMaxFramesInFlight];
		double mvPassTimes[eLightingPass_LastEnum];
		int mlTimedFrames;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_LIGHTING_H
