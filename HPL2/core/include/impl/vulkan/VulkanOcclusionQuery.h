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

#ifndef HPL_VULKAN_OCCLUSION_QUERY_H
#define HPL_VULKAN_OCCLUSION_QUERY_H

#include <vulkan/vulkan.h>

#include "graphics/OcclusionQuery.h"

namespace hpl {

	//-----------------------------------------

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	/**
	 * Uses a slot in the backend's per frame query pool. The engine polls FetchResults and does other work while
	 * the result is not ready, so it never waits for the GPU.
	 */
	class cVulkanOcclusionQuery : public iOcclusionQuery
	{
	public:
		cVulkanOcclusionQuery(cLowLevelGraphicsVulkan *apGfx);
		~cVulkanOcclusionQuery();

		void Begin();
		void End();
		bool FetchResults();
		unsigned int GetSampleCount();

	private:
		cLowLevelGraphicsVulkan *mpGfx;

		bool mbActive;					//Has a slot that the result is read from
		bool mbResultsAreFetched;
		int mlSlot;
		unsigned int mlFrameCount;		//Frame the slot belongs to
		unsigned long long mlSubmitCount;	//Submit count at End, if equal now the commands are not submitted
		int mlPollCount;				//Times the result was asked for before the commands were submitted
		unsigned int mlLastSampleCount;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_OCCLUSION_QUERY_H
